#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""XODK's host tool: sends a title to a console (or xemu) for the debugger, and runs xemu for debugging.

usage:
  xodk deploy XBOX_DIR --name NAME [--folder DRIVE_PATH] [--console HOST[:PORT]] [--ftp HOST[:PORT]] [--gdb HOST[:PORT]]
              [--active-address ADDRESS] [--launcher PATH] [--no-wait] [--json] [--timeout SECONDS]
  xodk doctor [--timeout SECONDS]
  xodk discover [--timeout SECONDS] [--save]
  xodk status [HOST[:PORT]]
  xodk log [HOST] [--all] [--seconds SECONDS] [--until TEXT] [--grep TEXT] [--timestamps] [--file PATH]
  xodk wait HOST[:PORT] [--timeout SECONDS]
  xodk monitor HOST[:PORT] COMMAND...
  xodk screenshot [HOST[:PORT]] OUT.png [--wait-for-title NAME] [--timeout SECONDS] [--aspect auto|4:3|16:9]
  xodk screenshot --pixels FILE --display TEXT OUT.png [--aspect auto|4:3|16:9]
  xodk console info|reboot [--ftp HOST[:PORT]] [--console HOST[:PORT]] [--active-address ADDRESS] [--folder DRIVE_PATH]
  xodk console launch NAME|PATH [--ftp HOST[:PORT]] [--console HOST[:PORT]] [--active-address ADDRESS] [--folder DRIVE_PATH]
  xodk console delete NAME [--ftp HOST[:PORT]] [--active-address ADDRESS] [--folder DRIVE_PATH]
  xodk console list PATH [--ftp HOST[:PORT]] [--active-address ADDRESS]
  xodk console install-dash [--ftp HOST[:PORT]]
  xodk console poweroff [--ftp HOST[:PORT]]
  xodk console extensions [--ftp HOST[:PORT]]
  xodk console extension NAME on|off [--reboot] [--ftp HOST[:PORT]]
  xodk console setup [--ftp HOST[:PORT]] [--dry-run] [--no-boot-video] [--debugger OXOS_GDB_XOS]
  xodk console dash [--ftp HOST[:PORT]] [--console HOST[:PORT]] [--active-address ADDRESS] [--timeout SECONDS]
  xodk serial-bridge DEVICE [--port PORT] [--baud BAUD]
  xodk xemu releases [--json]
  xodk xemu setup [FOLDER] [--oxos-release latest|vX.Y.Z] [--bios BIOS] [--base-disk QCOW2|ZIP] [--debugger OXOS_GDB_XOS]
                  [--launcher-xbe XBE] [--launcher-iso ISO] [--wait-in DRIVE_PATH] [--window]
  xodk xemu start FOLDER [--iso ISO] [--emulator-gdb PORT] [--ftp-port PORT] [--gdb-port PORT] [--http-port PORT]
                  [--ftp-passive-ports FIRST-LAST|none] [--lock FILE] [--window] [--pad|--no-pad]
  xodk xemu stop FOLDER
  xodk xemu delete FOLDER
  xodk xemu install [--version TAG] [--to PATH]
  xodk xemu address [FOLDER] [console|ftp]
  xodk pad [--xemu FOLDER] press|hold|down|up|stick|trigger|dpad|release|state|play ...
  xodk xemu settings SETTINGS_JSON [--ftp-port PORT] [--gdb-port PORT]
  xodk vscode TEMPLATE OUT --sdk SDK --debug-build FOLDER

deploy: XBOX_DIR (a title's build/xbox folder) goes to FOLDER\\NAME\\ on the console through its launcher's FTP server and
is started there, waiting for gdb at its start; the tool returns once the console's debugger (OXOS's oxos_gdb) answers.
FOLDER: --folder, else the console's development folder as XODK Dash's SITE INFO names it (dev_folder_ftp), else
E:\\XODK-DEV. --console is the debugger (HOST or HOST:PORT, port 2159 by default; xemu: localhost:12159).
  - The FTP server: --ftp HOST[:PORT] (xemu: localhost:12121), or the answer on UDP port 2161 to a broadcast ("XODK?"
    for XODK Dash, "OXOS?" for OXOS's FTP server). When none answers, the debugger is asked over gdb's protocol to make
    NAME wait for gdb and to start a launcher (--launcher; by default XODK Dash, then OXOS's FTP server).
  - The wait for gdb: XODK Dash shares the card, so its console's debugger answers while it runs (SITE INFO
    debugger=installed): the tool asks it (`monitor title \\FOLDER\\NAME\\`, `monitor wait on`) before SITE LAUNCH.
  - --active-address: active-mode FTP, the data connections coming back to ADDRESS (xemu's network: 10.0.2.2, the PC
    as the console sees it; xemu forwards no passive ports).
  - --no-wait: the title starts at once: the debugger's wait for gdb is turned off (a debug session leaves it on), and
    the tool returns once the title is started. --json prints what was sent and started as one line of JSON.
--console and --ftp default to XODK_CONSOLE and XODK_FTP from the environment, else from local.mk in the current folder
(as `make` reads them); without an FTP server named, the console's launcher is found by broadcast.
doctor: checks LLVM 21, Python, gdb, xemu and its console, /dev/uinput, and every console on the network (the dash's and
the debugger's versions, the wait for gdb), and says what to fix.
console setup: this SDK's XODK Dash installed and first under [dashboard], oxos_gdb turned on (its settings written when
there are none), --no-boot-video; files changed are kept as NAME.xodk-backup; --dry-run says what it would do. console
install-dash: only the dash. console extensions: OXOS's extensions as JSON (SITE EXTENSIONS: this start's state, the
next start's on or off); console extension NAME on|off [--reboot]: oxos_gdb (the debugger) or another turned on or off. xemu install: xemu for this user (Linux: the release's AppImage, checked; macOS: Homebrew).
xemu address: a running xemu's addresses (XODK_TARGET=xemu uses them).
discover: the launchers (XODK Dash, OXOS's FTP server) and debuggers (oxos_gdb) that answer a broadcast on UDP 2161, as
one line of JSON with their addresses.
log: the console's debug text (titles' printf and debug output) as it comes, read from the debugger's 16 KB log ring over
UDP 2161 (OXOS-LOG, oxos_gdb 1.2.1 on): the title is never stopped. It starts from now and says how much earlier text
the debugger keeps; --all starts from the oldest text kept. --until TEXT ends once TEXT came (a test's "NAME: done"
line), --seconds bounds the wait. --timestamps puts the PC's time before each line; --file PATH appends the text to a
file too (the debugger's log goes on across title restarts, so one file holds a session).
status: the debugger's status line as JSON (the title that runs, waiting=1 when titles wait for gdb at their start,
held=1 while one is held for gdb now, peer the attached gdb's address), and in words. It is asked over UDP (the
discovery answer), which does not stop the console; `monitor info` only when that has no answer. --wait-for-title watches
the same way and stops the console once, to read the frame.
console: the launcher's FTP side for XODK's VS Code extension: `info` prints its SITE INFO facts, the dev builds in
the deploy folder and XODK Dash's title folders with their titles (SITE TITLES) as JSON, `deploy-folder` makes one of
the title folders the deploy folder, `launch` starts a dev build or any XBE or folder by its path (F:\\Games\\x\\default.xbe, a
folder's default.xbe) through the launcher's FTP server, or through the debugger (`monitor launch`) when the launcher
does not answer, `dash` starts XODK Debug Dash the same way (ending the title that runs; OXOS's FTP server when the
dash is not installed), `delete` removes a dev build, `list` lists a folder as JSON, `reboot` restarts the console, `poweroff` switches it off.
serial-bridge: gdb over the console's serial port (a USB serial adapter on a debug kit's or a Super I/O's COM1, 115200 8N1),
for titles that hold the network card for themselves: gdb connects to 127.0.0.1:PORT (0: a free one, printed); the
debugger's packets go to gdb and the console's log lines are printed here; a NUL every 3 seconds between gdb's packets
tells the console's debugger a PC is on the port. --status asks once at the start what runs (`monitor info`; the title
pauses for a moment and resumes).
wait: returns once the debugger answers a packet: gdb connecting before that can stall in xemu's port forward.
screenshot: saves the picture on the console's screen as a PNG. The debugger names the frame on screen (`monitor
display`: its physical address, size, pitch and format, OXOS 0.6.8 and its oxos_gdb 1.2.0 on); the pixels are read through the GPU's
linear view (0xF0000000 + physical), where tiled buffers read untiled. The title pauses while the frame is read (a
moment) and then resumes. The picture is the frame on screen: a whole one, which the GPU no longer draws into. The
debugger lets the GPU finish what it can first (`gpu idle`); a title whose GPU waits on its own interrupts, which do not
run while it is stopped, answers `gpu busy`, which changes nothing about the picture. Binary reads (`x`) where the
debugger has them, else hex (`m`). --pixels and --display turn a frame read some other way (VS Code's
debug session) into the PNG: the bytes from the linear view and `monitor display`'s answer. --wait-for-title NAME
first waits (--timeout, 60 s) until the debugger names a title whose path holds NAME and the screen is not all black.
The PNG has the shape the TV shows: a frame narrower than 16:9 (480 lines: 640 or 720 x 480) is stretched to 16:9 (854 x
480) when the video output is widescreen (`aspect 16:9`) or the console's widescreen setting is on (`widescreen_setting
on`; titles that follow it draw squeezed, anamorphic, for the TV to stretch), else shown 4:3 (640 x 480); 720p and 1080i
frames are 16:9 already, and 1080i's frame (one field, 1920 x 540) is shown at 1920 x 1080, each line twice.
--aspect 4:3 or 16:9 overrides it (a 4:3-only title on a console set to widescreen).
monitor: sends gdb's `monitor COMMAND` to the debugger and prints its answer (e.g. `xodk monitor oxos-gdb.local wait on`).
vscode: the SDK's VS Code files (TEMPLATE, the SDK's vscode/) into OUT (a title's .vscode/) with the SDK's path and the
title's debug build folder filled in; files already in OUT stay as they are.
xemu: a console made of xemu. `setup` once makes FOLDER (OXOS's kernel, a copy of a disk with oxos_gdb at the fixed
10.0.2.100, the launcher as the disc); `start` runs it with its FTP server and debugger forwarded to PC ports and prints
the console settings that reach them (`settings` writes them into a title's .vscode/settings.json; FOLDER/run/status.json
has them for XODK's VS Code extension, --json prints them); then deploy and
attach as to any console. --emulator-gdb runs a disc under xemu's own GDB server instead. --pad (by default when xemu
runs offscreen and /dev/uinput is writable) makes a Linux uinput pad for the folder and binds controller port 1
to it alone; `xemu stop` removes it. Every other xemu the tool starts ignores these pads, and `xodk pad` warns of a
running xemu that does not. On macOS and Windows xemu's window always shows, and `xodk pad` drives the running
xemu through OXOS's remote pad.
`xemu install` fetches xemu's release for this user: the AppImage as ~/.local/bin/xemu on Linux, the zip into
~/.xodk/programs/xemu on Windows; on macOS it runs Homebrew's cask.
`xemu delete` deletes a stopped xemu's instance: the files `setup` and `start` wrote in FOLDER (the BIOS, the disk, the
EEPROM, the launcher's disc, run/'s files, gdb's symbols in symbols/ and the OXOS release files in downloads/), then the
folders that leaves empty.
Files xodk did not write stay, and it names them.
pad: drives that pad from the terminal (`xodk pad press A`, `xodk pad stick LEFT 1 0 0.5`, `xodk pad play FILE`;
`xodk pad --help` lists the commands); FOLDER is ~/.xodk/xemu unless --xemu names another.

Standard library only; every wait has a timeout.
"""
import argparse
import atexit
import base64
import bisect
import collections
import ctypes
import ftplib
import functools
import io
import json
import math
import os
import pathlib
import re
import shutil
import signal
import socket
import select
import struct
import zlib
import subprocess
import sys
import threading
import time
import urllib.parse

# POSIX only. Windows has its own ways for what they do here: msvcrt's file locks, and the Win32 calls for a serial
# port (WindowsSerialPort); the uinput pad is Linux's alone.
try:
    import fcntl
    import termios
except ImportError:
    fcntl = None
    termios = None
WINDOWS = sys.platform == "win32"

DEBUGGER_PORT = 2159
DISCOVERY_PORT = 2161
# XODK Dash answers "XODK?" with "xodk_dash KEY=VALUE;..."; OXOS's FTP server "OXOS?" with "oxos_ftp MAC IP".
DISCOVERY_QUESTIONS = (b"XODK?", b"OXOS?")
FTP_PORT = 21
# Where OXOS's releases are.
OXOS_RELEASES = "https://api.github.com/repos/kooscode/oxos/releases"
# The launchers the debugger is asked to start, in order: XODK Dash (the debug dashboard), then OXOS's FTP server.
LAUNCHERS = ["C:\\OXOS\\apps\\xodk_dash.xbe", "C:\\OXOS\\apps\\oxos_ftp.xbe"]
# How long deploy waits for a named launcher's FTP server before asking the debugger to start one.
LAUNCHER_GRACE_SECONDS = 30
# Where titles go on the console when neither --folder nor the console names a folder.
DEFAULT_DEPLOY_FOLDER = "E:\\XODK-DEV"

# xemu's network as the console sees it: the PC, the address of the first DHCP client (the launcher, then the titles),
# and the debugger's fixed address (written into oxos_gdb.ini by `xemu setup`), outside the DHCP pool (10.0.2.15-30) so that no title
# is given it.
XEMU_PC_ADDRESS = "10.0.2.2"
XEMU_FIRST_DHCP_ADDRESS = "10.0.2.15"
XEMU_DEBUGGER_ADDRESS = "10.0.2.100"
XEMU_NETWORK_DEVICE = "xemu-netdev"
# The PC's ports forwarded to them: not 2159, which a serial bridge to a real console takes.
XEMU_FTP_PORT = 12121
XEMU_DEBUGGER_PORT = 12159
# TCP: the PC's port forwarded to the console's HTTP port 80 (OXOS's File Manager, a title's web server).
XEMU_HTTP_PORT = 12180
HTTP_PORT = 80
# TCP: FTP's passive data ports, forwarded one to one (the PC's port N reaches the console's N), which XODK Dash in xemu
# uses for PASV and EPSV and names with the address 127.0.0.1 (its ftp_passive_ports and ftp_passive_address, written by
# setup): a file manager on the PC in passive mode then reaches them through localhost.
XEMU_FTP_PASSIVE_PORTS = "12200-12231"
XEMU_FTP_PASSIVE_ADDRESS = "127.0.0.1"
# UDP: the PC's ports forwarded to the discovery port 2161 of the launcher (XODK Dash answers "XODK?") and of the
# debugger (OXOS's oxos_gdb answers "OXOS-GDB?"): a broadcast does not cross xemu's NAT, so the questions go there.
XEMU_LAUNCHER_DISCOVERY_PORT = 12161
XEMU_DEBUGGER_DISCOVERY_PORT = 12162
# Where `xodk xemu setup` puts its xemu without a folder named (the VS Code extension looks there too).
DEFAULT_XEMU_FOLDER = "~/.xodk/xemu"
# The EEPROM's video settings (https://xboxdevwiki.net/EEPROM): the user section's checksum and its video flags, and the
# flags for the HD modes a component (HDTV) cable offers: 480p, 720p and 1080i.
EEPROM_USER_SECTION = (0x60, 0xC0)
EEPROM_VIDEO_FLAGS = 0x94
# The factory section, under a checksum of the same kind, and the network card's MAC address in it.
EEPROM_FACTORY_SECTION = (0x30, 0x60)
EEPROM_MAC_ADDRESS = 0x40
VIDEO_480P = 0x00080000
VIDEO_720P = 0x00020000
VIDEO_1080I = 0x00040000

# oxos_gdb.ini on xemu's disk. The fixed address is what the port forward reaches: without it the forward goes nowhere.
# No title waits for gdb unless asked (--wait-in): the deploy tool asks the debugger for the title it starts.
DEBUGGER_INI = (
    "; Written by XODK's `xodk xemu setup`: oxos_gdb on xemu's network at the address xemu's port forward reaches.\r\n"
    "name = oxos-gdb-xemu.local\r\n"
    "transport = network\r\n"
    f"static_ip = {XEMU_DEBUGGER_ADDRESS}/24 gateway {XEMU_PC_ADDRESS}\r\n"
    f"port = {DEBUGGER_PORT}\r\n"
    "wait_for_gdb = {wait}\r\n"
    "title = {title_filter}\r\n"
    "title_symbols =\r\n")
EXTENSION_SECTION = "[oxos_gdb]\r\nextension = oxos_gdb.xos\r\nenabled = yes\r\nlogging_enabled = yes\r\n"


def debugger_name(host, port):
    """How messages name the debugger: XODK_DEBUGGER_NAME (the VS Code extension sets it for a console on a serial port,
    whose debugger is reached through the serial helper's local port), else its address."""
    return os.environ.get("XODK_DEBUGGER_NAME") or f"the debugger at {host}:{port}"


def say(text):
    print(f"xodk: {text}", flush=True)


def fail(text):
    say(f"error: {text}")
    sys.exit(1)


def tcp_host(host):
    """The host a TCP connection is opened to: localhost as 127.0.0.1. xemu forwards the PC's IPv4 ports and the serial
    bridge listens on 127.0.0.1; Windows tries localhost's IPv6 address first and takes two seconds to give up on
    each connection nothing accepts there."""
    return "127.0.0.1" if host == "localhost" else host


def host_and_port(text, default_port):
    host, _, port = text.rpartition(":") if text.count(":") == 1 else (text, "", "")
    return (host, int(port)) if port else (text, default_port)


# --- gdb's remote protocol (the parts the tool needs: packets, monitor commands, detach)

def local_setting(name):
    """A setting as `make` sees it: the environment, else the title's local.mk in the current folder (NAME := VALUE,
    NAME ?= VALUE or NAME = VALUE), else None."""
    if os.environ.get(name, "").strip():
        return os.environ[name].strip()
    try:
        text = pathlib.Path("local.mk").read_text(errors="replace")
    except OSError:
        return None
    value = None
    for line in text.splitlines():
        match = re.match(rf"\s*(?:export\s+)?{name}\s*(?::=|\?=|=)\s*(.*?)\s*(?:#.*)?$", line)
        if match:
            value = match.group(1) or None
    return value


def windows_process(pid):
    """(whether process pid runs, the path of its program) on Windows, through a handle that only queries it."""
    kernel32 = ctypes.WinDLL("kernel32")
    kernel32.OpenProcess.restype = ctypes.c_void_p
    kernel32.OpenProcess.argtypes = (ctypes.c_ulong, ctypes.c_int, ctypes.c_ulong)
    kernel32.GetExitCodeProcess.argtypes = (ctypes.c_void_p, ctypes.POINTER(ctypes.c_ulong))
    kernel32.QueryFullProcessImageNameW.argtypes = (ctypes.c_void_p, ctypes.c_ulong, ctypes.c_wchar_p, ctypes.POINTER(ctypes.c_ulong))
    kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)
    process = kernel32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not process:
        return False, ""
    try:
        exit_code = ctypes.c_ulong()
        running = bool(kernel32.GetExitCodeProcess(process, ctypes.byref(exit_code))) and exit_code.value == 259  # STILL_ACTIVE
        path = ctypes.create_unicode_buffer(32768)
        length = ctypes.c_ulong(len(path))
        named = kernel32.QueryFullProcessImageNameW(process, 0, path, ctypes.byref(length))
        return running, path.value if named else ""
    finally:
        kernel32.CloseHandle(process)


def process_runs(pid):
    """Whether a process with this PID runs. On POSIX os.kill(pid, 0) asks without signalling; on Windows signal 0 is
    CTRL_C_EVENT, which would interrupt every process of this console, so the process is opened instead."""
    if WINDOWS:
        return windows_process(pid)[0]
    try:
        os.kill(pid, 0)
    except OSError:
        return False
    return True


def process_command(pid):
    """What process pid runs, for telling the program a PID file was written for from another one that was given its
    number since: the command line on Linux (/proc) and macOS (ps), on Windows the path of the program alone (another
    process's command line is not read there). None when it cannot be found out."""
    try:
        if WINDOWS:
            return windows_process(pid)[1] or None
        if pathlib.Path("/proc").exists():
            return pathlib.Path(f"/proc/{pid}/cmdline").read_bytes().replace(b"\0", b" ").decode(errors="replace")
        listed = subprocess.run(["ps", "-p", str(pid), "-o", "command="], capture_output=True, text=True, errors="replace", timeout=10)
        return listed.stdout.strip() or None
    except (OSError, subprocess.SubprocessError):
        return None


def process_is(pid, word):
    """Whether process pid runs and is the program word names: word is in its command line; on Windows, where only the
    program's path is known, in the program's name, or the program is a Python (pad-relay and pad-server run in one).
    A process that cannot be asked counts as the program."""
    if not process_runs(pid):
        return False
    command = process_command(pid)
    if command is None:
        return True
    if WINDOWS:
        name = pathlib.PureWindowsPath(command).name.lower()
        return word in name or (word != "xemu" and name.startswith(("python", "py.")))
    return word in command


def stop_process(pid, runs, seconds=10):
    """Ends process pid: SIGTERM, and SIGKILL when runs() still says it runs after seconds. Windows has no signal that
    asks a process to end: there the process and those it started are ended at once (taskkill)."""
    if WINDOWS:
        try:
            subprocess.run(["taskkill", "/PID", str(pid), "/T", "/F"], capture_output=True, timeout=30)
        except (OSError, subprocess.SubprocessError):
            pass
        if runs():
            try:
                os.kill(pid, signal.SIGTERM)  # TerminateProcess
            except OSError:
                pass
        return
    try:
        os.kill(pid, signal.SIGTERM)
    except ProcessLookupError:
        return
    deadline = time.monotonic() + seconds
    while runs() and time.monotonic() < deadline:
        time.sleep(0.1)
    if runs():
        try:
            os.kill(pid, signal.SIGKILL)
        except ProcessLookupError:
            pass


def udp_socket():
    """A UDP socket. On Windows a datagram sent to a port nothing listens on (a console that is off, an xemu that has
    not booted yet) makes the socket's next receive fail with a connection reset; that report is turned off
    (SIO_UDP_CONNRESET), so a question without an answer times out there as on the other systems."""
    probe = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    if WINDOWS:
        off, returned = ctypes.c_ulong(0), ctypes.c_ulong(0)
        ctypes.WinDLL("ws2_32").WSAIoctl(ctypes.c_size_t(probe.fileno()), 0x9800000C, ctypes.byref(off), ctypes.sizeof(off), None, 0,
                                         ctypes.byref(returned), None, None)
    return probe


def detached():
    """Popen's arguments for a program that outlives the tool: a session of its own; on Windows a process group of its
    own without the tool's console, whose Ctrl+C or closing would end the program with it."""
    if WINDOWS:
        return {"creationflags": subprocess.DETACHED_PROCESS | subprocess.CREATE_NEW_PROCESS_GROUP}
    return {"start_new_session": True}


def try_lock(file):
    """Takes the exclusive lock of an open file without waiting (flock; on Windows msvcrt's lock on the file's first
    byte), held until the file is closed. False when another process holds it."""
    try:
        if fcntl:
            fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        else:
            import msvcrt
            file.seek(0)
            msvcrt.locking(file.fileno(), msvcrt.LK_NBLCK, 1)
    except OSError:
        return False
    return True


def xemu_address(folder, which):
    """The running xemu's address in folder (its run/status.json): the debugger (console) or the FTP server (ftp)."""
    try:
        status = json.loads((pathlib.Path(folder).expanduser() / "run" / "status.json").read_text())
        pid = status.get("pid")
        if pid and not process_runs(int(pid)):
            return None
    except (OSError, ValueError):
        return None
    return status.get("xodk.consoleAddress" if which == "console" else "xodk.ftpAddress")


def console_setting(name):
    """XODK_CONSOLE or XODK_FTP as `make` sees them: with XODK_TARGET=xemu (the environment or local.mk) the running
    xemu's addresses (XODK_XEMU_FOLDER, by default ~/.xodk/xemu), else local_setting."""
    if (local_setting("XODK_TARGET") or "console") == "xemu":
        folder = local_setting("XODK_XEMU_FOLDER") or DEFAULT_XEMU_FOLDER
        return xemu_address(folder, "console" if name == "XODK_CONSOLE" else "ftp")
    return local_setting(name)


def xemu_print_address(arguments):
    address = xemu_address(arguments.folder, arguments.which)
    if not address:
        fail(f"no xemu runs for {arguments.folder}: start it with `make xemu` (or `xodk xemu start`)")
    print(address)


class RemoteDebugger:
    """A connection to a gdb stub: packets with checksums and acknowledgements, from GDB's documentation."""

    def __init__(self, host, port, timeout=10):
        self.connection = socket.create_connection((tcp_host(host), port), timeout=timeout)
        self.connection.settimeout(timeout)
        # Each packet waits for its answer: without TCP_NODELAY the acknowledgement and the next packet sit out the
        # delayed-ACK timer, about 45 ms a packet (a screenshot took 82 s in xemu, 5 s with it).
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.pending = b""
        # Replies already in pending and acknowledged (count_and_acknowledge), not yet returned by reply.
        self.acknowledged = 0
        self.detached = False

    def count_and_acknowledge(self):
        """Acknowledges every whole reply that has arrived and was not acknowledged yet, before it is parsed: OXOS's
        debugger up to 0.6.10 sends a reply again when its `+` comes 330 ms late, which put every later reply one
        out of step while many reads were in flight (a reply's `$` and `#` never appear inside it: they are escaped)."""
        whole, position = 0, 0
        while (start := self.pending.find(b"$", position)) >= 0:
            end = self.pending.find(b"#", start)
            if end < 0 or len(self.pending) < end + 3:
                break
            whole += 1
            position = end + 3
        if whole > self.acknowledged:
            self.connection.sendall(b"+" * (whole - self.acknowledged))
            self.acknowledged = whole

    def close(self):
        """Ends the connection; after an error partway, with a detach first (best effort, a short wait), so the debugger does
        not go on treating the console as attached to a client that is gone."""
        if not self.detached:
            try:
                self.connection.settimeout(2)
                self.detach()
            except (OSError, ConnectionError):
                pass
        close_with_reset(self.connection)

    def _read_byte(self):
        if not self.pending:
            self.pending = self.connection.recv(4096)
            if not self.pending:
                raise ConnectionError("the debugger closed the connection")
        byte, self.pending = self.pending[:1], self.pending[1:]
        return byte

    def send(self, body):
        packet = b"$" + body + b"#" + f"{sum(body) % 256:02x}".encode()
        for _ in range(3):
            self.connection.sendall(packet)
            if self._read_byte() == b"+":
                return
        raise ConnectionError("the debugger did not acknowledge a packet")

    def reply(self):
        while self._read_byte() != b"$":
            pass  # an acknowledgement or noise before the packet
        # The body up to `#` and its two checksum digits, taken from what was received in whole pieces (a byte at a
        # time copied each 4 KB reply over and over).
        while (end := self.pending.find(b"#")) < 0 or len(self.pending) < end + 3:
            more = self.connection.recv(65536)
            if not more:
                raise ConnectionError("the debugger closed the connection")
            self.pending = b"$" + self.pending + more
            self.count_and_acknowledge()
            self.pending = self.pending[1:]
        body, self.pending = self.pending[:end], self.pending[end + 3:]
        if self.acknowledged > 0:
            self.acknowledged -= 1
        else:
            self.connection.sendall(b"+")
        # Replies that came with this one are acknowledged now, not when they are read.
        self.count_and_acknowledge()
        return body

    def stop(self):
        """Makes sure the target is stopped (it stops when gdb connects; Ctrl-C if it did not)."""
        self.send(b"?")
        try:
            return self.reply()
        except socket.timeout:
            self.connection.sendall(b"\x03")
            return self.reply()

    def monitor(self, command):
        """gdb's `monitor COMMAND` (qRcmd): the debugger's printed answer, and whether it ended in OK."""
        self.send(b"qRcmd," + command.encode().hex().encode())
        text = ""
        while True:
            body = self.reply()
            if body.startswith(b"O") and body != b"OK":
                text += bytes.fromhex(body[1:].decode()).decode(errors="replace")
                continue
            return text, body == b"OK"

    def features(self):
        """The largest packet the debugger takes (qSupported's PacketSize, 4096 when it does not say), and whether it
        answers binary memory reads (`x`, binary-upload+)."""
        self.send(b"qSupported")
        answer = self.reply()
        match = re.search(rb"PacketSize=([0-9a-fA-F]+)", answer)
        return (int(match.group(1), 16) if match else 4096), b"binary-upload+" in answer

    def read_memory(self, address, length, chunk, window=1, binary=False):
        """Reads length bytes from the target's memory at address, chunk bytes per packet, with up to window packets
        sent before their answers come (the debugger answers them in order; a round trip per packet is what costs, not
        the bytes). binary: `x` reads (raw bytes with escapes; a reply may be shorter than asked when its escapes take
        room, and the rest is asked for again), else `m` (hex)."""
        requests = [(offset, min(chunk, length - offset)) for offset in range(0, length, chunk)]
        data = bytearray(length)
        sent = 0
        index = 0
        while index < len(requests):
            while sent < len(requests) and sent < index + window:
                request_offset, request_count = requests[sent]
                body = f"{'x' if binary else 'm'}{address + request_offset:x},{request_count:x}".encode()
                self.connection.sendall(b"$" + body + b"#" + f"{sum(body) % 256:02x}".encode())
                sent += 1
            offset, count = requests[index]
            body = self.reply()
            if body.startswith(b"E") and len(body) == 3:
                raise ConnectionError(f"the debugger could not read {count} bytes at 0x{address + offset:08x} ({body.decode()})")
            if binary:
                if not body.startswith(b"b"):
                    raise ConnectionError(f"unexpected answer to a binary read: {body[:16]!r}")
                got = unescape_binary(body[1:])
            else:
                got = bytes.fromhex(expand_run_lengths(body).decode())
            if not got or len(got) > count:
                raise ConnectionError(f"the debugger answered {len(got)} bytes for {count} at 0x{address + offset:08x}")
            data[offset:offset + len(got)] = got
            if len(got) < count:
                requests.append((offset + len(got), count - len(got)))
            index += 1
        return bytes(data)

    def send_and_reply(self, body):
        self.send(body)
        return self.reply()

    def detach(self):
        self.detached = True
        self.send(b"D")
        try:
            self.reply()
        except (socket.timeout, ConnectionError):
            pass


def expand_run_lengths(body):
    """Undoes the remote protocol's run-length encoding: `X*n` is X repeated ord(n) - 29 more times (GDB's documentation)."""
    if b"*" not in body:
        return body
    out = bytearray()
    index = 0
    while index < len(body):
        if body[index:index + 1] == b"*" and out:
            out += out[-1:] * (body[index + 1] - 29)
            index += 2
            continue
        out += body[index:index + 1]
        index += 1
    return bytes(out)


def unescape_binary(body):
    """A binary reply's bytes: `}` followed by a byte stands for that byte ^ 0x20 (GDB's documentation)."""
    if b"}" not in body:
        return body
    out = bytearray()
    escaped = False
    for byte in body:
        if escaped:
            out.append(byte ^ 0x20)
            escaped = False
        elif byte == 0x7D:
            escaped = True
        else:
            out.append(byte)
    return bytes(out)


def close_with_reset(connection):
    """Closes a connection to the debugger with a reset (SO_LINGER 0). OXOS's debugger answers a client's FIN but never
    closes its own side, which leaves the connection half-open (here FIN-WAIT-2, in xemu's port forward CLOSE-WAIT and
    FIN_WAIT_2) until the next client replaces it; a reset ends it on both sides at once (2026-11-29)."""
    try:
        connection.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack("ii", 1, 0))
    except OSError:
        pass
    connection.close()


def wait_for_debugger(host, port, timeout):
    """Waits until the debugger at host:port answers a packet. One connection at a time, kept until it answers or is
    closed: xemu's port forward accepts at once and goes on trying the console behind it, so a connection given up
    early would reach the debugger later and take gdb's place (the debugger serves the newest)."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            connection = socket.create_connection((tcp_host(host), port), timeout=3)
        except OSError:
            time.sleep(1)
            continue
        answered = False
        try:
            connection.sendall(b"$qSupported#37")
            while time.monotonic() < deadline:
                connection.settimeout(max(0.1, deadline - time.monotonic()))
                data = connection.recv(256)
                if not data:
                    break
                if b"$" in data or b"+" in data:
                    answered = True
                    break
            if answered:
                # A detach, so the debugger does not go on treating the console as attached to this connection (oxos_gdb
                # before 1.2.1 then held the running title until the next client came).
                connection.sendall(b"+$D#44")
                connection.settimeout(2)
                connection.recv(256)
        except OSError:
            pass
        close_with_reset(connection)
        if answered:
            return True
        time.sleep(1)
    return False


# --- Finding and using the console's FTP server

def parse_facts(text):
    """XODK Dash's facts, KEY=VALUE separated by ';' (its SITE INFO answer and its discovery answer)."""
    facts = {}
    for item in text.strip().split(";"):
        key, equals, value = item.partition("=")
        if equals:
            facts[key.strip()] = value.strip()
    return facts


def discover_ftp_servers(seconds):
    """The launchers' FTP servers that answer on UDP 2161 within seconds: [(ip, mac)], XODK Dash's first."""
    found = []
    with udp_socket() as probe:
        probe.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        probe.settimeout(0.3)
        deadline = time.monotonic() + seconds
        next_question = 0.0
        while time.monotonic() < deadline:
            if time.monotonic() >= next_question:
                for question in DISCOVERY_QUESTIONS:
                    try:
                        probe.sendto(question, ("255.255.255.255", DISCOVERY_PORT))
                    except OSError:
                        pass
                next_question = time.monotonic() + 1
            try:
                answer, sender = probe.recvfrom(256)
            except socket.timeout:
                continue
            text = answer.decode(errors="replace")
            if text.startswith("xodk_dash "):
                facts = parse_facts(text[len("xodk_dash "):])
                server = (facts.get("ip", sender[0]), facts.get("mac", ""))
                if server in found:
                    found.remove(server)
                found.insert(0, server)
                continue
            words = text.split()
            if len(words) == 3 and words[0] == "oxos_ftp" and all(server[0] != words[2] for server in found):
                found.append((words[2], words[1]))
        return found


def neighbour_mac(address):
    """The MAC address this PC's ARP table has for address (Linux's /proc/net/arp, Windows's `arp -a`), or None."""
    if WINDOWS:
        try:
            listed = subprocess.run(["arp", "-a", address], capture_output=True, text=True, errors="replace", timeout=10).stdout
        except (OSError, subprocess.SubprocessError):
            return None
        return windows_arp_mac(listed, address)
    try:
        for line in pathlib.Path("/proc/net/arp").read_text().splitlines()[1:]:
            fields = line.split()
            if fields[0] == address:
                return fields[3].lower()
    except OSError:
        pass
    return None


def windows_arp_mac(listed, address):
    """The MAC address `arp -a` lists for address (a line "  192.168.1.50   00-50-f2-12-34-56   dynamic"), with colons
    and in lower case as the consoles' answers write theirs; None when it lists none."""
    for line in listed.splitlines():
        fields = line.split()
        if len(fields) >= 2 and fields[0] == address and re.fullmatch(r"([0-9A-Fa-f]{2}-){5}[0-9A-Fa-f]{2}", fields[1]):
            return fields[1].replace("-", ":").lower()
    return None


def servers_on_console(servers, debugger_host, debugger_port=DEBUGGER_PORT):
    """The servers on the debugger's console: at the debugger's address (xemu), or at its MAC address with bit 0 of the
    last byte clear (a console's debugger has an address of its own). All of them when the console cannot be told:
    no debugger named, a serial bridge on this PC, or a debugger whose MAC address is not known."""
    if not debugger_host:
        return servers
    try:
        address = socket.gethostbyname(debugger_host)
    except OSError:
        return servers
    if address.startswith("127."):
        return servers
    debugger_mac = neighbour_mac(address) or ((quiet_status(debugger_host, debugger_port) or {}).get("mac") or "").lower().replace("-", ":")
    if not debugger_mac:
        return [server for server in servers if server[0] == address] or servers
    title_mac = debugger_mac[:-2] + f"{int(debugger_mac[-2:], 16) & ~1:02x}"
    return [(ip, mac) for ip, mac in servers if ip == address or mac.lower().replace("-", ":") == title_mac]


def pick_ftp_server(servers, debugger_host):
    """One server: the one on the debugger's console, or the only one when no debugger was named. Another console's
    server is never taken for a named console: with several consoles on, a deploy would start the title on the wrong one."""
    own = servers_on_console(servers, debugger_host)
    if len(own) == 1:
        return own[0][0]
    if not own:
        fail(f"no launcher's FTP server answered on {debugger_host}'s console (" + ", ".join(f"{ip} {mac}" for ip, mac in servers)
             + " are other consoles); name it with --ftp")
    fail("several FTP servers answered (" + ", ".join(f"{ip} {mac}" for ip, mac in own) + "); name one with --ftp")


class ConsoleFtp(ftplib.FTP):
    """ftplib with active mode that names another address in PORT (the PC as an emulated console sees it)."""

    def __init__(self, active_address=None, timeout=30):
        super().__init__(timeout=timeout)
        self.active_address = active_address

    def connect(self, host="", port=0, timeout=-999, source_address=None):
        return super().connect(tcp_host(host), port, timeout, source_address)

    def makeport(self):
        listener = socket.create_server(("", 0))
        listener.settimeout(self.timeout)
        self.sendport(self.active_address or self.sock.getsockname()[0], listener.getsockname()[1])
        return listener

    def ntransfercmd(self, cmd, rest=None):
        """A data connection in the mode set, else in the other one: an emulated console's NAT passes passive data only
        to the ports its setup forwarded, and active data only back to the PC's address as it sees it (xemu: 10.0.2.2)."""
        try:
            return super().ntransfercmd(cmd, rest)
        except (OSError, ftplib.error_temp) as error:
            local = self.host in ("localhost", "::1") or self.host.startswith("127.")
            if not self.passiveserver and not local:
                raise
            if self.passiveserver:
                self.active_address = self.active_address or (XEMU_PC_ADDRESS if local else None)
            say(f"the FTP data connection failed in {'passive' if self.passiveserver else 'active'} mode ({error}); trying the other")
            self.set_pasv(not self.passiveserver)
            return super().ntransfercmd(cmd, rest)


def remove_folder(ftp, path):
    try:
        entries = list(ftp.mlsd(path))
    except ftplib.error_perm:
        return
    for name, facts in entries:
        if name in (".", ".."):
            continue
        if facts.get("type") == "dir":
            remove_folder(ftp, f"{path}/{name}")
        else:
            ftp.delete(f"{path}/{name}")
    ftp.rmd(path)


def clear_deploy_folder(ftp, target, name):
    """Removes the title's earlier copy. A folder the console will not remove (a file still open, or a folder left
    inconsistent by a hang: it lists empty but "not empty" to RMD) is renamed aside, so the deploy goes on."""
    try:
        remove_folder(ftp, target)
        return
    except ftplib.error_perm as error:
        problem = str(error)
    aside = f"{target}.stuck-{time.strftime('%Y%m%d-%H%M%S')}"
    try:
        ftp.rename(target, aside)
        say(f"{name}'s old folder cannot be removed ({problem}); renamed it to {aside.rsplit('/', 1)[-1]} (delete it later, or "
            "repair the disk)")
    except ftplib.error_perm as error:
        fail(f"{name}'s old folder on the console cannot be removed ({problem}) or renamed ({error}): deploy under another name "
             "(XODK_DEPLOY_NAME in local.mk, --name) until the disk is repaired")


def make_folder(ftp, path):
    try:
        ftp.mkd(path)
    except ftplib.error_perm:
        pass  # it exists


def upload_folder(ftp, local, remote):
    make_folder(ftp, remote)
    count = 0
    for entry in sorted(pathlib.Path(local).iterdir()):
        if entry.is_dir():
            count += upload_folder(ftp, entry, f"{remote}/{entry.name}")
        else:
            with open(entry, "rb") as data:
                ftp.storbinary(f"STOR {remote}/{entry.name}", data)
            count += 1
    return count


def open_ftp(host, port, active_address, retry_seconds=6):
    """Logs in to the FTP server at host:port. A first contact can fail for a few seconds while the PC learns the console's
    address (No route to host, refused): it is tried again for retry_seconds."""
    deadline = time.monotonic() + retry_seconds
    told = False
    while True:
        ftp = ConsoleFtp(active_address)
        try:
            ftp.connect(host, port)
            break
        except OSError as error:
            ftp.close()
            if time.monotonic() > deadline:
                raise
            if not told:
                say(f"the FTP server at {host}:{port} does not answer yet ({error}); retrying")
                told = True
            time.sleep(1)
    ftp.login("xodk", "xodk")
    if active_address:
        ftp.set_pasv(False)
    return ftp


# --- deploy

def ftp_path(drive_path):
    """A drive path (E:\\XODK-DEV\\title) as the FTP server names it (/E/XODK-DEV/title)."""
    drive, _, rest = drive_path.replace("/", "\\").partition(":")
    if len(drive) != 1:
        fail(f"{drive_path} is not a drive path (E:\\FOLDER)")
    return "/" + drive.upper() + "/".join([""] + [part for part in rest.split("\\") if part])


def title_filter(drive_path):
    """The part of a title's kernel path the debugger's title filter matches: \\XODK-DEV\\ for E:\\XODK-DEV."""
    return "\\" + "\\".join(part for part in drive_path.replace("/", "\\").partition(":")[2].split("\\") if part) + "\\"


def console_facts(ftp):
    """XODK Dash's SITE INFO answer as KEY: VALUE (dev_folder, dev_folder_ftp, debugger, ...); empty for another
    launcher."""
    try:
        answer = ftp.sendcmd("SITE INFO")
    except ftplib.Error:
        return {}
    return parse_facts(answer[4:] if answer[:3].isdigit() else answer)


def prepare_debugger(host, port, name, folder):
    """Asks the debugger to stop the title in folder\\name\\ at its start until gdb attaches (`monitor title`, `monitor
    wait on`), then detaches. Only while the launcher shares the card, so the debugger answers at once."""
    try:
        debugger = RemoteDebugger(host, port)
    except OSError as error:
        say(f"{debugger_name(host, port)} does not answer ({error}); the title will not wait for gdb")
        return
    try:
        debugger.stop()
        for command in (f"title {title_filter(folder)}{name}\\", "wait on"):
            text, accepted = debugger.monitor(command)
            if not accepted:
                say(f"the debugger refused `monitor {command}`: {text.strip()}")
        debugger.detach()
        say(f"the debugger will stop {name} at its start for gdb")
    except (OSError, ConnectionError) as error:
        say(f"the debugger did not take the title's wait ({error})")
    finally:
        debugger.close()


def ask_debugger_for_launcher(host, port, name, launcher, folder, hold=True):
    """Starts the launcher through the debugger, and makes the title wait for gdb at its start (hold), or turns that wait
    off (not hold), so the title runs at once."""
    say(f"no launcher's FTP server answered; asking {debugger_name(host, port)} to start {launcher}")
    try:
        debugger = RemoteDebugger(host, port)
    except OSError as error:
        fail(f"{debugger_name(host, port)} does not answer ({error})")
    try:
        debugger.stop()
        for command in (f"title {title_filter(folder)}{name}\\", "wait on" if hold else "wait off", f"launch {launcher}"):
            text, accepted = debugger.monitor(command)
            if not accepted:
                fail(f"the debugger refused `monitor {command}`: {text.strip()}")
        debugger.detach()
    except (OSError, ConnectionError) as error:
        fail(f"{debugger_name(host, port)} did not answer ({error or 'timed out'})")
    finally:
        debugger.close()


def ftp_answers(host, port, active_address, seconds=5, login=False):
    """Whether the FTP server at host:port takes a connection (and, with login, a login) within seconds. Through xemu's
    port forward a connection is taken at once even with nothing behind it: only the greeting or a login says so."""
    deadline = time.monotonic() + seconds
    while True:
        try:
            with ConsoleFtp(active_address, timeout=5) as ftp:
                ftp.connect(host, port)
                if login:
                    ftp.login("xodk", "xodk")
            return True
        except (OSError, EOFError, ftplib.Error):
            if time.monotonic() > deadline:
                return False
            time.sleep(1)


def deploy(arguments):
    disc = pathlib.Path(arguments.disc)
    if not (disc / "default.xbe").is_file():
        fail(f"{disc} has no default.xbe; build the title first")
    debugger_host, debugger_port = host_and_port(arguments.gdb or arguments.console or "", DEBUGGER_PORT)
    if arguments.ftp:
        arguments.ftp = follow_console(arguments, arguments.ftp)
        ftp_host, ftp_port = host_and_port(arguments.ftp, FTP_PORT)
        # A title that holds the network card (debugged over serial) leaves no launcher there: the debugger starts one.
        # First the launcher gets LAUNCHER_GRACE_SECONDS, for one still starting (a console or xemu just booted).
        if debugger_host and not ftp_answers(ftp_host, ftp_port, arguments.active_address, min(LAUNCHER_GRACE_SECONDS, arguments.timeout / 2)):
            launchers = [arguments.launcher] if arguments.launcher else LAUNCHERS
            for launcher in launchers:
                ask_debugger_for_launcher(debugger_host, debugger_port, arguments.name, launcher, arguments.folder or DEFAULT_DEPLOY_FOLDER,
                                          not arguments.no_wait)
                if ftp_answers(ftp_host, ftp_port, arguments.active_address, arguments.timeout / len(launchers)):
                    break
    else:
        servers = servers_on_console(discover_ftp_servers(2), debugger_host, debugger_port)
        if not servers:
            if not debugger_host:
                fail("no FTP server answered and no debugger was named (--console)")
            launchers = [arguments.launcher] if arguments.launcher else LAUNCHERS
            for launcher in launchers:
                ask_debugger_for_launcher(debugger_host, debugger_port, arguments.name, launcher, arguments.folder or DEFAULT_DEPLOY_FOLDER,
                                          not arguments.no_wait)
                servers = servers_on_console(discover_ftp_servers(arguments.timeout / len(launchers)), debugger_host, debugger_port)
                if servers:
                    break
            if not servers:
                fail(f"no launcher's FTP server answered within {arguments.timeout:.0f} s")
        ftp_host, ftp_port = pick_ftp_server(servers, debugger_host), FTP_PORT
    started = time.monotonic()
    deadline = started + arguments.timeout
    while True:
        try:
            ftp = open_ftp(ftp_host, ftp_port, arguments.active_address)
            break
        except OSError as error:
            if time.monotonic() > deadline:
                fail(f"the FTP server at {ftp_host}:{ftp_port} does not answer ({error})")
            time.sleep(1)
    with ftp:
        facts = console_facts(ftp)
        if arguments.folder:
            folder, remote_folder = arguments.folder, ftp_path(arguments.folder)
        elif facts.get("dev_folder_ftp"):
            folder, remote_folder = facts.get("dev_folder", facts["dev_folder_ftp"]), facts["dev_folder_ftp"]
        else:
            folder, remote_folder = DEFAULT_DEPLOY_FOLDER, ftp_path(DEFAULT_DEPLOY_FOLDER)
        say(f"sending {disc} to {folder}\\{arguments.name}\\ through {ftp_host}:{ftp_port}")
        make_folder(ftp, remote_folder)
        target = f"{remote_folder}/{arguments.name}"
        clear_deploy_folder(ftp, target, arguments.name)
        files = upload_folder(ftp, disc, target)
        # XODK Dash shares the card, so its console's debugger answers now: the title is to wait for gdb at its start.
        # XODK Dash says "installed" (loaded, no gdb connected); dashes before 2026-11-29 said "listening".
        debugger_running = debugger_host and facts.get("debugger") in ("installed", "listening")
        if debugger_running and not arguments.no_wait:
            prepare_debugger(debugger_host, debugger_port, arguments.name, folder)
        elif debugger_running:
            # An earlier debug session leaves the debugger's wait on: without this the title would sit on a black screen,
            # stopped at its first instruction, until gdb came.
            set_debugger_wait(debugger_host, debugger_port, False)
        say(f"{files} files sent in {time.monotonic() - started:.1f} s; starting {arguments.name}\\default.xbe")
        ftp.sendcmd(f"SITE LAUNCH {target}")
    summary = {"name": arguments.name, "folder": f"{folder}\\{arguments.name}", "files": files, "ftp": f"{ftp_host}:{ftp_port}",
               "waitsForGdb": bool(debugger_host) and not arguments.no_wait}
    if arguments.no_wait or not debugger_host:
        if arguments.json:
            print(json.dumps(summary), flush=True)
        return
    if not wait_for_debugger(debugger_host, debugger_port, arguments.timeout):
        fail(f"the debugger at {debugger_host}:{debugger_port} did not answer within {arguments.timeout:.0f} s")
    say(f"the debugger answers at {debugger_host}:{debugger_port} ({time.monotonic() - started:.1f} s); {arguments.name} waits for gdb")
    if arguments.json:
        print(json.dumps(summary), flush=True)


# --- The console's launcher, for the VS Code extension: its facts, its dev builds, launching, deleting, rebooting

def mac_base(mac):
    """A console's own MAC address from either of its network cards' (its debugger takes the card's and gives the dash and
    titles one with bit 0 of the last byte set, or the other way round): the last byte with bit 0 clear, lower case."""
    mac = (mac or "").lower().replace("-", ":")
    if len(mac) != 17:
        return None
    return mac[:-2] + f"{int(mac[-2:], 16) & ~1:02x}"


def console_mac(arguments):
    """The console's MAC (mac_base): XODK_CONSOLE_MAC, else its debugger's, asked over UDP; None when neither is known."""
    named = mac_base(local_setting("XODK_CONSOLE_MAC"))
    if named:
        return named
    console = getattr(arguments, "console", None) or getattr(arguments, "gdb", None)
    if console:
        facts = quiet_status(*host_and_port(console, DEBUGGER_PORT))
        if facts:
            return mac_base(facts.get("mac"))
    return None


def follow_console(arguments, ftp_address, seconds=3):
    """The FTP address to use: ftp_address while its server answers; when it does not, the same console's dash as a
    broadcast finds it (by MAC: the dash's address changes when the debugger is turned on or off, and when the router
    hands out another), said in one line. ftp_address as it was when the console is not found."""
    host, port = host_and_port(ftp_address, FTP_PORT)
    if port != FTP_PORT or host_is_this_pc(host) or ftp_answers(host, port, getattr(arguments, "active_address", None), seconds):
        return ftp_address
    mac = console_mac(arguments)
    if not mac:
        return ftp_address
    launchers, _ = discover_consoles(2)
    for launcher in launchers:
        found = launcher.get("facts", {}).get("mac") or launcher.get("mac")
        if mac_base(found) == mac:
            moved = launcher["ftp"].rpartition(":")[0]
            say(f"the console's dash moved from {host} to {moved} (its address changes when the debugger is turned on or off); "
                "leave XODK_FTP empty to have it found")
            return moved
    return ftp_address


def find_console_ftp(arguments):
    """--ftp, else XODK_FTP (the environment or local.mk), else the one launcher that answers a broadcast (the one on
    --console's console when several do)."""
    if arguments.ftp:
        arguments.ftp = follow_console(arguments, arguments.ftp)
        return arguments.ftp
    servers = discover_ftp_servers(2)
    if not servers:
        fail("no launcher's FTP server answered a broadcast; name it with --ftp HOST[:PORT] or XODK_FTP")
    console = getattr(arguments, "console", None)
    arguments.ftp = pick_ftp_server(servers, host_and_port(console, DEBUGGER_PORT)[0] if console else None)
    return arguments.ftp


def open_console_ftp(arguments):
    host, port = host_and_port(find_console_ftp(arguments), FTP_PORT)
    try:
        return open_ftp(host, port, arguments.active_address)
    except (OSError, EOFError, ftplib.Error) as error:
        fail(f"the FTP server at {host}:{port} does not answer ({error})")


def remote_deploy_folder(arguments, facts):
    if arguments.folder:
        return arguments.folder, ftp_path(arguments.folder)
    if facts.get("dev_folder_ftp"):
        return facts.get("dev_folder", facts["dev_folder_ftp"]), facts["dev_folder_ftp"]
    return DEFAULT_DEPLOY_FOLDER, ftp_path(DEFAULT_DEPLOY_FOLDER)


def console_titles(ftp):
    """XODK Dash's title folders and their titles (SITE TITLES) as [{folder, deploy, titles: [{folder, xbes: [{path,
    name}]}]}], each title folder's titles grouped by their own folder; None when the launcher does not answer it."""
    try:
        answer = ftp.sendcmd("SITE TITLES")
    except ftplib.Error:
        return None
    folders = []
    for line in answer.splitlines()[1:-1]:
        fields = line.strip().split("\t")
        if fields[0] == "folder" and len(fields) >= 3:
            folders.append({"folder": fields[1], "deploy": fields[2] == "deploy", "titles": []})
        elif fields[0] == "title" and len(fields) >= 4:
            location = next((each for each in folders if each["folder"].lower() == fields[1].lower()), None)
            if location is None:
                continue
            title_folder = fields[2].rsplit("\\", 1)[0]
            title = next((each for each in location["titles"] if each["folder"] == title_folder), None)
            if title is None:
                title = {"folder": title_folder, "xbes": []}
                location["titles"].append(title)
            title["xbes"].append({"path": fields[2], "name": fields[3]})
    return folders


def console_info(arguments):
    """Prints the launcher's facts (SITE INFO), the dev builds in the deploy folder and the title folders with their
    titles (SITE TITLES; for an older dash, the deploy folder's builds) as one line of JSON."""
    with open_console_ftp(arguments) as ftp:
        facts = console_facts(ftp)
        folder, remote = remote_deploy_folder(arguments, facts)
        builds = []
        try:
            builds = sorted(name for name, entry in ftp.mlsd(remote) if entry.get("type") == "dir" and name not in (".", ".."))
        except ftplib.Error:
            pass
        title_folders = console_titles(ftp) if facts else None
        if title_folders is None:
            title_folders = [{"folder": folder, "deploy": True, "titles": [
                {"folder": f"{folder}\\{name}", "xbes": [{"path": f"{folder}\\{name}\\default.xbe", "name": name}]} for name in builds]}]
        print(json.dumps({"facts": facts, "deployFolder": folder, "builds": builds, "titleFolders": title_folders,
                          "greeting": ftp.getwelcome()}), flush=True)


def console_deploy_folder(arguments):
    """Makes one of XODK Dash's title folders the deploy folder (SITE DEPLOY-FOLDER)."""
    with open_console_ftp(arguments) as ftp:
        try:
            ftp.sendcmd(f"SITE DEPLOY-FOLDER {ftp_path(drive_path(arguments.path))}")
        except ftplib.Error as error:
            fail(f"{arguments.path}: {str(error)[4:] or error}")
    say(f"the deploy folder is {drive_path(arguments.path)}")


def is_console_path(text):
    """Whether text names a place on the console (F:\\Games\\x, /F/Games/x, \\Device\\...) rather than a dev build's name."""
    return ":" in text or text.startswith(("/", "\\"))


def drive_path(text):
    """A path on the console as a drive path with backslashes: F:\\Games\\x from /F/Games/x or F:/Games/x."""
    text = text.strip().replace("/", "\\")
    if text.startswith("\\") and len(text) > 2 and text[2] in "\\" and text[1].isalpha():
        text = f"{text[1]}:{text[2:]}"
    elif text.startswith("\\") and len(text) == 2 and text[1].isalpha():
        text = f"{text[1]}:\\"
    return text.rstrip("\\") if len(text) > 3 else text


def xbe_of(path):
    """An XBE's path, or a folder's default.xbe."""
    return path if path.lower().endswith(".xbe") else path.rstrip("\\") + "\\default.xbe"


def launch_through_debugger(arguments, path):
    """`monitor launch PATH`: the debugger starts the title when the target goes on, which the detach does."""
    host, port = host_and_port(arguments.console, DEBUGGER_PORT)
    try:
        debugger = RemoteDebugger(host, port, timeout=10)
    except OSError as error:
        fail(f"neither the launcher's FTP server nor {debugger_name(host, port)} answers ({error})")
    try:
        debugger.stop()
        text, accepted = debugger.monitor(f"launch {path}")
        if not accepted:
            fail(f"the debugger did not take `launch {path}`: {text.strip() or 'refused'}")
        debugger.detach()
    except (OSError, ConnectionError) as error:
        fail(f"{debugger_name(host, port)} did not answer ({error or 'timed out'})")
    finally:
        debugger.close()
    say(f"started {path} through {debugger_name(host, port)}")


def set_debugger_wait(host, port, on):
    """`monitor wait on|off`: whether titles stop at their first instruction until gdb attaches. Says so when the debugger
    does not take it; never fails."""
    try:
        debugger = RemoteDebugger(host, port, timeout=5)
    except OSError as error:
        say(f"{debugger_name(host, port)} does not answer ({error}); its wait for gdb stays as it was")
        return
    try:
        debugger.stop()
        text, accepted = debugger.monitor("wait on" if on else "wait off")
        if not accepted:
            say(f"the debugger refused `monitor wait {'on' if on else 'off'}`: {text.strip()}")
        debugger.detach()
    except (OSError, ConnectionError) as error:
        say(f"the debugger did not take `monitor wait` ({error or 'timed out'})")
    finally:
        debugger.close()


def release_debugger_wait(arguments):
    """Turns the debugger's wait for gdb off (`monitor wait off`), so a title started without gdb runs: a debug session
    leaves it on for its title's next start. Nothing happens when no debugger is named or it does not answer."""
    if not arguments.console:
        return
    host, port = host_and_port(arguments.console, DEBUGGER_PORT)
    try:
        debugger = RemoteDebugger(host, port, timeout=3)
    except OSError:
        return
    try:
        debugger.stop()
        text, accepted = debugger.monitor("wait off")
        if not accepted:
            say(f"the debugger refused `monitor wait off`: {text.strip()}; the title may wait for gdb")
        debugger.detach()
    except (OSError, ConnectionError) as error:
        say(f"the debugger did not take `monitor wait off` ({error or 'timed out'}); the title may wait for gdb")
    finally:
        debugger.close()


def console_launch(arguments):
    """Starts a dev build (by its name) or any XBE or folder on the console (by its path), without gdb: through the
    launcher's FTP server (SITE LAUNCH) while it answers, else through the debugger. The debugger's wait for gdb is turned
    off first (--console), so the title runs at once."""
    path = drive_path(arguments.name) if is_console_path(arguments.name) else None
    release_debugger_wait(arguments)
    if arguments.ftp:
        try:
            ftp = open_ftp(*host_and_port(arguments.ftp, FTP_PORT), arguments.active_address)
        except (OSError, EOFError, ftplib.Error) as error:
            ftp = None
            if not arguments.console:
                fail(f"the FTP server at {arguments.ftp} does not answer ({error}), and no debugger was named (--console)")
        if ftp is not None:
            with ftp:
                if path:
                    remote = ftp_path(path)
                else:
                    _, folder = remote_deploy_folder(arguments, console_facts(ftp))
                    remote = f"{folder}/{arguments.name}"
                try:
                    answer = ftp.sendcmd(f"SITE LAUNCH {remote}")
                except ftplib.error_perm as error:
                    fail(f"{path or arguments.name}: {str(error)[4:] or error}")
            say(f"started {path or arguments.name} through the launcher ({answer[4:]})")
            return
    if not arguments.console:
        fail("no launcher's FTP server or debugger named (--ftp, --console)")
    if not path:
        path = f"{arguments.folder or DEFAULT_DEPLOY_FOLDER}\\{arguments.name}"
    launch_through_debugger(arguments, xbe_of(path))


def launcher_answers(arguments, debugger_host, seconds):
    """Whether the console's launcher answers within seconds: its FTP server at --ftp, else a discovery answer from the
    debugger's address (the launchers share the network card with the debugger)."""
    if arguments.ftp:
        return ftp_answers(*host_and_port(arguments.ftp, FTP_PORT), arguments.active_address, seconds)
    try:
        address = socket.gethostbyname(debugger_host)
    except OSError:
        address = debugger_host
    servers = discover_ftp_servers(seconds)
    # Through a serial bridge on this PC the debugger's address says nothing about the console's: any launcher counts.
    if address.startswith("127."):
        return bool(servers)
    # On a console the debugger has a network address of its own (its MAC is the title's with bit 0 of the last byte set):
    # a launcher at the debugger's address (xemu), or at that MAC, is this console's.
    debugger_mac = neighbour_mac(address)
    title_mac = debugger_mac[:-2] + f"{int(debugger_mac[-2:], 16) & ~1:02x}" if debugger_mac else None
    return any(ip == address or (title_mac and mac.lower().replace("-", ":") == title_mac) for ip, mac in servers)


def host_is_this_pc(host):
    try:
        return socket.gethostbyname(host).startswith("127.")
    except OSError:
        return False


def console_dash(arguments):
    """Starts XODK Debug Dash, which ends the title that runs: through the launcher's FTP server while it answers, else
    through the debugger, then OXOS's FTP server when the dash does not come up (a console without the dash). The
    debugger's wait for gdb is turned off first (--console): the debug session is over, so the title's next start runs."""
    release_debugger_wait(arguments)
    if arguments.ftp:
        try:
            # A short wait: while a title runs, nothing answers there.
            with ConsoleFtp(arguments.active_address, timeout=5) as ftp:
                ftp.connect(*host_and_port(arguments.ftp, FTP_PORT))
                ftp.login("xodk", "xodk")
                ftp.sendcmd(f"SITE LAUNCH {ftp_path(LAUNCHERS[0])}")
            say(f"started {LAUNCHERS[0]} through the launcher")
            return
        except (OSError, EOFError, ftplib.Error):
            pass
    if not arguments.console:
        fail("no launcher's FTP server answers and no debugger was named (--console)")
    host, _ = host_and_port(arguments.console, DEBUGGER_PORT)
    # Through a serial bridge on this PC with no FTP server named, nothing on the network can confirm the dash: start it
    # once (`monitor launch` takes effect at the detach).
    if not arguments.ftp and host_is_this_pc(host):
        launch_through_debugger(arguments, LAUNCHERS[0])
        return
    for launcher in LAUNCHERS:
        launch_through_debugger(arguments, launcher)
        if launcher_answers(arguments, host, arguments.timeout / len(LAUNCHERS)):
            return
        say(f"{launcher} did not answer within {arguments.timeout / len(LAUNCHERS):.0f} s")
    fail("no launcher came up; the console runs what it ran before")


def read_extensions(ftp):
    """XODK Dash's SITE EXTENSIONS as a list of dicts (name, file, state, next, version, status), or None when the dash is
    older than the command."""
    try:
        answer = ftp.sendcmd("SITE EXTENSIONS")
    except ftplib.error_perm as error:
        if str(error).startswith("504"):
            return None
        fail(f"SITE EXTENSIONS: {str(error)[4:] or error}")
    listed = []
    for line in answer.splitlines()[1:-1]:
        fields = (line.strip("\r").lstrip(" ") + "\t" * 5).split("\t")[:6]
        listed.append(dict(zip(("name", "file", "state", "next", "version", "status"), fields)))
    return listed


def console_extensions(arguments):
    """Prints the console's OXOS extensions as one line of JSON, as XODK Dash's SITE EXTENSIONS lists them: what the kernel
    loaded for this start (state) and what the next start loads (next)."""
    with open_console_ftp(arguments) as ftp:
        listed = read_extensions(ftp)
    if listed is None:
        fail("this XODK Dash has no SITE EXTENSIONS: `xodk console install-dash` installs this SDK's")
    print(json.dumps(listed), flush=True)


def console_extension(arguments):
    """Turns an OXOS extension (oxos_gdb, the debugger) on or off through XODK Dash (SITE EXTENSION), or by editing
    oxos_extensions.ini over FTP on an older dash; with --reboot the console restarts so the change takes effect."""
    with open_console_ftp(arguments) as ftp:
        try:
            answer = ftp.sendcmd(f"SITE EXTENSION {arguments.extension} {arguments.state.upper()}")
            say(answer[4:])
        except ftplib.error_perm as error:
            if not str(error).startswith("504"):
                fail(f"{arguments.extension}: {str(error)[4:] or error}")
            if arguments.extension != "oxos_gdb":
                fail("this XODK Dash has no SITE EXTENSION: `xodk console install-dash` installs this SDK's")
            text = read_console_file(ftp, "/C/OXOS/oxos_extensions.ini") or ""
            if arguments.state == "on":
                text = with_debugger_section(text)
            else:
                text = ini_with_section_values(text, "oxos_gdb", {"enabled": "no"})
            ftp.storbinary("STOR /C/OXOS/oxos_extensions.ini", io.BytesIO(text.encode()))
            say(f"oxos_gdb is {arguments.state} from the next start (written into oxos_extensions.ini)")
        if arguments.reboot:
            try:
                ftp.sendcmd("SITE REBOOT")
            except (EOFError, OSError, ftplib.Error):
                pass
            say("the console restarts")


def console_poweroff(arguments):
    """Switches the console off through its launcher (SITE POWEROFF)."""
    with open_console_ftp(arguments) as ftp:
        try:
            ftp.sendcmd("SITE POWEROFF")
        except (EOFError, OSError, ftplib.Error):
            pass  # the console went away while answering
    say("the console switches off")


def sdk_dash_version():
    """The version of this SDK's XODK Dash (tools/xodk_dash/xodk_dash.version beside its XBE), or None."""
    dash = find_sdk_dash()
    try:
        return dash.with_suffix(".version").read_text().strip() if dash else None
    except OSError:
        return None


def dash_version_note(facts):
    """A line when the console's XODK Dash is not this SDK's (its facts' version), else None."""
    ours, theirs = sdk_dash_version(), facts.get("version")
    if ours and theirs and ours != theirs:
        return f"the console runs XODK Dash {theirs}, this SDK has {ours}: `xodk console install-dash` installs it"
    return None


def console_install_dash(arguments):
    """Installs this SDK's XODK Dash as C:\\OXOS\\apps\\xodk_dash.xbe through the console's FTP server, then starts it."""
    dash = find_sdk_dash()
    if not dash:
        fail("this SDK has no tools/xodk_dash/xodk_dash.xbe")
    with open_console_ftp(arguments) as ftp:
        facts = console_facts(ftp)
        make_folder(ftp, "/C/OXOS/apps")
        with open(dash, "rb") as data:
            ftp.storbinary("STOR /C/OXOS/apps/xodk_dash.xbe.new", data)
        try:
            ftp.delete("/C/OXOS/apps/xodk_dash.xbe")
        except ftplib.error_perm:
            pass
        ftp.rename("/C/OXOS/apps/xodk_dash.xbe.new", "/C/OXOS/apps/xodk_dash.xbe")
        say(f"installed XODK Dash {sdk_dash_version() or ''} over {facts.get('version', 'the one there')}; starting it")
        try:
            ftp.sendcmd("SITE LAUNCH /C/OXOS/apps/xodk_dash.xbe")
        except (EOFError, OSError, ftplib.Error):
            pass  # the dash ends while it answers


# --- Setting a console up, and checking everything

CONSOLE_DEBUGGER_INI = ("; Written by XODK's `xodk console setup`: oxos_gdb on the network and the serial port.\r\n"
                        "name = oxos-gdb.local\r\ntransport = both\r\nport = 2159\r\nwait_for_gdb = no\r\n")
DASH_PATH = "C:\\OXOS\\apps\\xodk_dash.xbe"


def ini_with_section_values(text, section, values):
    """An INI file's text with keys of [section] set (each line rewritten where it is, or added to the section; the
    section added at the end when missing)."""
    lines = [line for line in text.replace("\r\n", "\n").split("\n")]
    while lines and lines[-1] == "":
        lines.pop()
    start = next((index for index, line in enumerate(lines) if line.strip().lower() == f"[{section}]"), None)
    if start is None:
        lines += ([""] if lines else []) + [f"[{section}]"] + [f"{key} = {value}" for key, value in values.items()]
        return "\r\n".join(lines) + "\r\n"
    end = next((index for index in range(start + 1, len(lines)) if lines[index].strip().startswith("[")), len(lines))
    for key, value in values.items():
        for index in range(start + 1, end):
            if not lines[index].lstrip().startswith((";", "#")) and lines[index].split("=", 1)[0].strip().lower() == key:
                lines[index] = f"{key} = {value}"
                break
        else:
            lines.insert(end, f"{key} = {value}")
            end += 1
    return "\r\n".join(lines) + "\r\n"


def ini_section_values(text, section):
    """[section]'s keys and values, in order."""
    values, inside = {}, False
    for line in text.replace("\r\n", "\n").split("\n"):
        stripped = line.strip()
        if stripped.startswith("["):
            inside = stripped.lower() == f"[{section}]"
        elif inside and "=" in stripped and not stripped.startswith((";", "#")):
            key, _, value = stripped.partition("=")
            values[key.strip().lower()] = value.strip()
    return values


def read_console_file(ftp, path):
    """A file's text on the console, or None when it is not there."""
    data = []
    try:
        ftp.retrbinary(f"RETR {path}", data.append)
    except ftplib.error_perm:
        return None
    return b"".join(data).decode(errors="replace")


def console_setup(arguments):
    """Sets a console with OXOS up for XODK through its FTP server: this SDK's XODK Dash as C:\\OXOS\\apps\\xodk_dash.xbe and
    the first dashboard, the debugger extension oxos_gdb turned on (its settings written when there are none), and with
    --no-boot-video OXOS's boot video off. Every file it changes is kept as NAME.xodk-backup first. --dry-run only says
    what it would change."""
    changes = []
    with open_console_ftp(arguments) as ftp:
        if read_console_file(ftp, "/C/OXOS/oxos_settings.ini") is None and not any(True for _ in ftp.mlsd("/C/OXOS")):
            fail("the console has no C:\\OXOS: install OXOS's BIOS first (github.com/kooscode/oxos)")
        facts = console_facts(ftp)
        dash = find_sdk_dash()
        try:
            installed_size = ftp.size("/C/OXOS/apps/xodk_dash.xbe")
        except ftplib.Error:
            installed_size = None
        # The running dash's version, unless the SDK's file is already in place (it runs after the restart).
        if dash and (dash_version_note(facts) or not facts) and installed_size != dash.stat().st_size:
            changes.append(("install", "/C/OXOS/apps/xodk_dash.xbe", dash, f"XODK Dash {sdk_dash_version() or ''}"))
        try:
            debugger_there = any(name.lower() == "oxos_gdb.xos" for name, _ in ftp.mlsd("/C/OXOS/extensions"))
        except ftplib.error_perm:
            debugger_there = False
        if arguments.debugger:
            changes.append(("install", "/C/OXOS/extensions/oxos_gdb.xos", pathlib.Path(arguments.debugger), "oxos_gdb from --debugger"))
        elif not debugger_there:
            say("warning: the console has no C:\\OXOS\\extensions\\oxos_gdb.xos (it comes with OXOS's releases, or name one with "
                "--debugger): without it nothing can be debugged")
        extensions = read_console_file(ftp, "/C/OXOS/oxos_extensions.ini") or ""
        if ini_section_values(extensions, "oxos_gdb").get("enabled", "").lower() != "yes":
            # Through the dash (it keeps every other line of the file) when it has SITE EXTENSION, else written here.
            through_dash = read_extensions(ftp) is not None and (debugger_there or arguments.debugger)
            changes.append(("site" if through_dash else "write", "/C/OXOS/oxos_extensions.ini",
                            "EXTENSION oxos_gdb ON" if through_dash else with_debugger_section(extensions), "oxos_gdb turned on"))
        if read_console_file(ftp, "/C/OXOS/extensions/oxos_gdb.ini") is None:
            changes.append(("write", "/C/OXOS/extensions/oxos_gdb.ini", CONSOLE_DEBUGGER_INI, "oxos_gdb's settings (network and serial)"))
        settings = read_console_file(ftp, "/C/OXOS/oxos_settings.ini") or ""
        dashboards = ini_section_values(settings, "dashboard")
        listed = [value for key, value in sorted(dashboards.items()) if re.fullmatch(r"dashboard_\d+", key) and value]
        if not listed or listed[0].lower() != DASH_PATH.lower():
            order = [DASH_PATH] + [path for path in listed if path.lower() != DASH_PATH.lower()]
            values = {f"dashboard_{index + 1}": path for index, path in enumerate(order[:8])}
            settings = ini_with_section_values(settings, "dashboard", values)
            changes.append(("write", "/C/OXOS/oxos_settings.ini", settings, "XODK Dash first in [dashboard]"))
        if arguments.no_boot_video and ini_section_values(settings, "boot_video").get("boot_video_enabled", "").lower() != "no":
            settings = ini_with_section_values(settings, "boot_video", {"boot_video_enabled": "no"})
            changes = [change for change in changes if change[1] != "/C/OXOS/oxos_settings.ini"]
            changes.append(("write", "/C/OXOS/oxos_settings.ini", settings, "XODK Dash first, boot video off"))
        if not changes:
            say("the console is set up for XODK already")
            return
        for kind, path, _, what in changes:
            say(f"{'would change' if arguments.dry_run else 'changing'} {path}: {what}")
        if arguments.dry_run:
            return
        for kind, path, content, _ in changes:
            old = []
            try:
                ftp.retrbinary(f"RETR {path}", old.append)
                ftp.storbinary(f"STOR {path}.xodk-backup", io.BytesIO(b"".join(old)))
            except ftplib.error_perm:
                pass
            make_folder(ftp, path.rsplit("/", 1)[0])
            if kind == "site":
                ftp.sendcmd(f"SITE {content}")
            elif kind == "install":
                with open(content, "rb") as data:
                    ftp.storbinary(f"STOR {path}", data)
            else:
                ftp.storbinary(f"STOR {path}", io.BytesIO(content.encode()))
    say("done; restart the console (`xodk console reboot`) so OXOS loads the debugger and starts XODK Dash first")


def check_line(ok, what, fix=""):
    say(f"{'ok  ' if ok else 'FIX '} {what}" + ("" if ok or not fix else f": {fix}"))
    return ok


def find_llvm_21():
    """LLVM 21's clang as make/toolchain.mk finds it, or None."""
    folders = [os.environ.get("XODK_LLVM", ""), "/opt/llvm-21.1.8", "/usr/lib/llvm-21", "/opt/homebrew/opt/llvm@21", "/usr/local/opt/llvm@21"]
    for folder in filter(None, folders):
        clang = pathlib.Path(folder) / "bin" / ("clang.exe" if WINDOWS else "clang")
        if clang.is_file():
            try:
                version = subprocess.run([str(clang), "-dumpversion"], capture_output=True, text=True, timeout=30).stdout.strip()
            except (OSError, subprocess.TimeoutExpired):
                continue
            if version.split(".")[0] == "21":
                return clang
    return None


def console_extensions_of(launchers, status):
    """The extensions (SITE EXTENSIONS) of the console whose debugger said status, through its dash; None unknown."""
    mac = mac_base(status.get("mac"))
    for launcher in launchers:
        if mac_base(launcher.get("facts", {}).get("mac")) != mac:
            continue
        try:
            with open_ftp(*host_and_port(launcher["ftp"], FTP_PORT), None, retry_seconds=2) as ftp:
                return read_extensions(ftp)
        except (OSError, EOFError, ftplib.Error):
            return None
    return None


def doctor(arguments):
    """Checks everything a title's build-run-debug loop needs, on this PC and on the consoles it finds, and says what to fix."""
    good = True
    good &= check_line(find_llvm_21() is not None, "LLVM 21 (clang, lld)",
                       "brew install llvm@21 lld@21, or set XODK_LLVM" if sys.platform == "darwin" else
                       "unpack LLVM 21.1.8's release for Windows to a folder without spaces and set XODK_LLVM to it (C:/llvm-21.1.8)" if WINDOWS else
                       "unpack LLVM 21.1.8's release to /opt/llvm-21.1.8, install clang-21 lld-21 llvm-21, or set XODK_LLVM")
    good &= check_line(sys.version_info >= (3, 10), f"Python {sys.version.split()[0]}", "Python 3.10 or later")
    # The same default as xodk.mk's XODK_GDB.
    gdb = "i386-elf-gdb" if sys.platform == "darwin" else "gdb" if WINDOWS else "gdb-multiarch"
    check_line(bool(shutil.which(os.environ.get("XODK_GDB", gdb))), f"{gdb} (for debugging from a terminal)",
               "brew install i386-elf-gdb" if sys.platform == "darwin" else
               "w64devkit's bin folder on the PATH (its gdb reads main.elf)" if WINDOWS else "install gdb-multiarch")
    xemu = next((str(pathlib.Path(place).expanduser()) for place in (os.environ.get("XODK_XEMU", ""), *XEMU_PLACES)
                 if place and pathlib.Path(place).expanduser().is_file()), None) or shutil.which("xemu")
    check_line(bool(xemu), f"xemu{' at ' + xemu if xemu else ''} (an emulated console)", "`xodk xemu install`")
    folder = pathlib.Path(local_setting("XODK_XEMU_FOLDER") or DEFAULT_XEMU_FOLDER).expanduser()
    check_line((folder / "hdd.qcow2").is_file(), f"an xemu console in {folder}", "`make xemu_setup` (once)")
    if xemu_address(folder, "console"):
        say(f"     xemu runs: {xemu_address(folder, 'console')} (debugger), {xemu_address(folder, 'ftp')} (FTP); `make run XODK_TARGET=xemu`")
    if sys.platform.startswith("linux"):
        problem = uinput_problem()
        check_line(problem is None, "/dev/uinput writable (`xodk pad` drives xemu's controller)",
                   "ask the person to run (it needs root):\n" + (problem or ""))
    launchers, debuggers = discover_consoles(arguments.timeout)
    if not launchers and not debuggers:
        say("     no console answered on this network (fine for xemu only; a console needs OXOS, XODK Dash and its debugger on)")
    named_ftp, named_console = local_setting("XODK_FTP"), local_setting("XODK_CONSOLE")
    found_ftp = {launcher["ftp"].rpartition(":")[0] for launcher in launchers}
    found_console = {debugger["console"].rpartition(":")[0] for debugger in debuggers}
    if named_ftp and launchers and host_and_port(named_ftp, FTP_PORT)[0] not in found_ftp:
        check_line(False, f"XODK_FTP = {named_ftp} (local.mk or the environment)",
                   f"no dash answers there (found: {', '.join(sorted(found_ftp))}); leave XODK_FTP empty, or `xodk discover --save`")
    if named_console and debuggers and host_and_port(named_console, DEBUGGER_PORT)[0] not in found_console \
            and not host_is_this_pc(host_and_port(named_console, DEBUGGER_PORT)[0]):
        check_line(False, f"XODK_CONSOLE = {named_console} (local.mk or the environment)",
                   f"no debugger answers there (found: {', '.join(sorted(found_console))}); `xodk discover --save`")
    for launcher in launchers:
        facts = launcher.get("facts", {})
        note = dash_version_note(facts)
        check_line(not note, f"{launcher['ftp']}: {launcher['kind']} {facts.get('version', '')}, OXOS {facts.get('oxos_version', '?')}", note or "")
        debugger = facts.get("debugger")
        if facts and debugger not in ("installed", "listening", "connected"):
            fixes = {"disabled": f"turned off: `xodk console extension oxos_gdb on --reboot --ftp {launcher['ftp']}`",
                     "failed": f"failed to load: `xodk console extensions --ftp {launcher['ftp']}` says why",
                     "none": f"not installed: it comes with OXOS's releases (`xodk console setup --debugger FILE --ftp {launcher['ftp']}`)"}
            check_line(False, f"{launcher['ftp']}: its debugger ({debugger})", fixes.get(debugger, "`xodk console setup`, then restart the console"))
    for debugger in debuggers:
        status = debugger["status"]
        listed = console_extensions_of(launchers, status) or []
        version = next((entry["version"] for entry in listed if entry["name"] == "oxos_gdb" and entry["version"]), None)
        usb = next((entry for entry in listed if entry["name"] == "oxos_usb"), None)
        check_line("held" in status, f"{debugger['console']}: oxos_gdb {version or ''} (OXOS {status.get('kernel', '?')})".replace("  ", " "),
                   "older than 1.2.1: update OXOS to v0.6.9 or later for `xodk log` and recovery from dropped gdb sessions")
        host, debugger_port = host_and_port(debugger["console"], DEBUGGER_PORT)
        features = debugger_features(host, debugger_port)
        check_line(bool(features.values), f"{debugger['console']}: debugger features: {features.describe()}",
                   "no answer: update OXOS for oxos_gdb 1.2.3 or later")
        check_line(status.get("waiting") != "1", f"{debugger['console']}: titles start without waiting for gdb",
                   "`make run` turns the wait off")
        if listed:
            usb_loaded = usb is not None and "loaded" in usb["state"]
            host = debugger["console"]
            check_line(usb_loaded, f"{host}: oxos_usb {usb['version'] if usb else ''} (`xodk pad --console` drives its controllers)".replace("  ", " "),
                       "not installed: it comes with OXOS's releases" if usb is None else
                       f"turned off: `xodk console extension oxos_usb on --reboot --ftp ...` (while it runs, original controllers' memory units and headsets do not work)")
    sys.exit(0 if good else 1)


def console_list(arguments):
    """Lists a folder on the console over FTP as one line of JSON: [{name, folder}] (/ lists the drives)."""
    with open_console_ftp(arguments) as ftp:
        remote = "/" if arguments.path in ("", "/") else ftp_path(drive_path(arguments.path))
        try:
            entries = [{"name": name, "folder": facts.get("type") == "dir"} for name, facts in ftp.mlsd(remote) if name not in (".", "..")]
        except ftplib.error_perm as error:
            fail(f"{arguments.path}: {str(error)[4:] or error}")
    print(json.dumps(sorted(entries, key=lambda entry: (not entry["folder"], entry["name"].lower()))), flush=True)


def console_delete(arguments):
    with open_console_ftp(arguments) as ftp:
        _, remote = remote_deploy_folder(arguments, console_facts(ftp))
        remove_folder(ftp, f"{remote}/{arguments.name}")
    say(f"deleted {arguments.name}")


def console_reboot(arguments):
    with open_console_ftp(arguments) as ftp:
        try:
            ftp.sendcmd("SITE REBOOT")
        except (EOFError, OSError, ftplib.Error):
            pass  # the console went away while answering
    say("the console restarts")


def wait(arguments):
    host, port = host_and_port(arguments.debugger, DEBUGGER_PORT)
    if not wait_for_debugger(host, port, arguments.timeout):
        fail(f"{debugger_name(host, port)} did not answer within {arguments.timeout:.0f} s")
    say(f"the debugger answers at {host}:{port}")


def discover_consoles(seconds):
    """The launchers and debuggers on this network that answer a broadcast on UDP 2161 within seconds: XODK Dash
    ("XODK?"), OXOS's FTP server ("OXOS?") and OXOS's debugger ("OXOS-GDB?")."""
    launchers, debuggers = {}, {}
    with udp_socket() as probe:
        probe.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        probe.settimeout(0.3)
        deadline = time.monotonic() + seconds
        next_question = 0.0
        while time.monotonic() < deadline:
            if time.monotonic() >= next_question:
                for question in DISCOVERY_QUESTIONS + (b"OXOS-GDB?",):
                    try:
                        probe.sendto(question, ("255.255.255.255", DISCOVERY_PORT))
                    except OSError:
                        pass
                next_question = time.monotonic() + 1
            try:
                answer, sender = probe.recvfrom(1024)
            except socket.timeout:
                continue
            text = answer.decode(errors="replace").strip()
            if text.startswith("xodk_dash "):
                facts = parse_facts(text[len("xodk_dash "):])
                launchers[sender[0]] = {"kind": "xodk_dash", "ftp": f"{facts.get('ip', sender[0])}:{FTP_PORT}", "facts": facts}
            elif text.startswith("oxos_ftp "):
                words = text.split()
                address = words[2] if len(words) > 2 else sender[0]
                launchers.setdefault(sender[0], {"kind": "oxos_ftp", "ftp": f"{address}:{FTP_PORT}", "mac": words[1] if len(words) > 1 else ""})
            elif text.startswith("oxos_gdb "):
                status = parse_status_line(text)
                debuggers[sender[0]] = {"console": f"{status.get('ip') or sender[0]}:{status.get('port', DEBUGGER_PORT)}", "status": status}
    return list(launchers.values()), list(debuggers.values())


def parse_status_line(text):
    """The debugger's status line (`monitor info`, its discovery answer) as KEY: VALUE; title, the last, keeps its spaces."""
    text = text.strip()
    head, _, title = text.partition(" title=")
    status = dict(re.findall(r"(\w+)=(\S*)", head))
    if title or " title=" in text:
        status["title"] = title
    if "title_name" in status:
        status["title_name"] = urllib.parse.unquote(status["title_name"])
    return status


def save_console(launchers, debuggers):
    """Writes the one console found into local.mk in the current folder (XODK_CONSOLE, its debugger; XODK_CONSOLE_MAC;
    XODK_FTP left to the broadcast), with ?= so the environment and make's command line win."""
    consoles = {mac_base(d["status"].get("mac")) for d in debuggers} | {mac_base(l.get("facts", {}).get("mac") or l.get("mac")) for l in launchers}
    consoles.discard(None)
    if len(consoles) != 1:
        fail(f"{len(consoles)} consoles answered: --save needs exactly one (name the console with XODK_CONSOLE and XODK_CONSOLE_MAC)")
    mac = consoles.pop()
    values = {"XODK_CONSOLE_MAC": mac}
    if debuggers:
        values["XODK_CONSOLE"] = debuggers[0]["console"]
    path = pathlib.Path("local.mk")
    lines = path.read_text().splitlines() if path.is_file() else ["# This machine's console (bin/xodk discover --save)."]
    for name, value in values.items():
        pattern = re.compile(rf"\s*(?:export\s+)?{name}\s*(?::=|\?=|=)")
        lines = [line for line in lines if not pattern.match(line)] + [f"{name} ?= {value}"]
    lines = [line for line in lines if not re.match(r"\s*(?:export\s+)?XODK_FTP\s*(?::=|\?=|=)", line)]
    path.write_text("\n".join(lines) + "\n")
    say(f"wrote {path.resolve()}: " + ", ".join(f"{name} ?= {value}" for name, value in values.items())
        + " (XODK_FTP left empty: the dash is found by broadcast wherever it is)")


def discover(arguments):
    launchers, debuggers = discover_consoles(arguments.timeout)
    print(json.dumps({"launchers": launchers, "debuggers": debuggers}), flush=True)
    if arguments.save:
        save_console(launchers, debuggers)
    for launcher in launchers:
        note = dash_version_note(launcher.get("facts", {}))
        if note:
            say(f"{launcher['ftp']}: {note}")
        if launcher.get("facts", {}).get("debugger") == "disabled":
            say(f"{launcher['ftp']}: its debugger is turned off: `xodk console extension oxos_gdb on --reboot --ftp {launcher['ftp']}`")
    for debugger in debuggers:
        if "held" not in debugger["status"]:
            say(f"{debugger['console']}: its oxos_gdb is older than 1.2.1 (no `xodk log`, stale gdb sessions can hold titles): update OXOS")
    if not launchers and not debuggers:
        say("nothing answered: is the console on, on this network, and running XODK Dash or OXOS's debugger?")
        sys.exit(1)


def quiet_status(host, port):
    """The debugger's status line as KEY: VALUE, asked over UDP (its discovery answer, "OXOS-GDB?"): the console is not
    stopped, unlike `monitor info`. Asked at host's discovery port, or the port an xemu forwards to its debugger's; None
    without an answer."""
    console = f"{host}:{port}"
    discovery_port = xemu_debugger_discovery_port(console) or DISCOVERY_PORT
    try:
        address = socket.gethostbyname(host)
    except OSError:
        return None
    with udp_socket() as probe:
        probe.settimeout(0.7)
        for _ in range(3):
            try:
                probe.sendto(b"OXOS-GDB?", (address, discovery_port))
                answer, _ = probe.recvfrom(1024)
            except OSError:
                continue
            text = answer.decode(errors="replace")
            if text.startswith("oxos_gdb "):
                return parse_status_line(text)
    return None


# --- The debugger's features (OXOS-FEATURES? on UDP 2161, contract C0)
#
# The debugger lists what its oxos_gdb can do as key=value tokens; a key absent or 0 cannot work on this console or
# kernel. Tokens may come in any order and readers ignore keys they do not know. Each feature names the oxos_gdb version
# that provides it, for the one line that says what is missing.

FEATURES_QUESTION = b"OXOS-FEATURES?"
FEATURE_TRY_SECONDS = 0.4
# (key, revision): the oxos_gdb version that provides it, and the words `xodk doctor` prints for it.
DEBUGGER_FEATURES = {
    ("sample", 1): ("1.2.3", "CPU samples"),
    ("sample", 2): ("1.2.3", "counters in samples"),
    ("mem", 1): ("1.2.3", "memory reads while the title runs"),
    ("mem", 2): ("1.2.3", "the request word written over UDP"),
    ("pmc", 1): ("1.2.3", "hardware counters"),
    ("threads", 1): ("1.2.3", "the thread list"),
    ("switch", 1): ("1.2.3", "thread switch records"),
    ("logtimes", 1): ("1.2.3", "time stamps of the log's lines"),
    ("memory", 1): ("1.2.3", "memory held outside the title"),
    ("irqs", 1): ("1.2.3", "interrupt counts"),
}


class DebuggerFeatures:
    """What a debugger's oxos_gdb can do: the OXOS-FEATURES answer's key=value tokens (contract C0), or from the oxos_gdb
    1.2.3 fallback only sample=1 (it answered OXOS-SAMPLE info). Unknown keys stay in values and are ignored."""

    def __init__(self, values=None, version=None):
        self.values = dict(values or {})
        # The oxos_gdb version OXOS-FEATURES names (gdb=); None from the fallback or without an answer.
        self.version = version

    def revision(self, key):
        """The revision a key reports (0: absent or not a number; both mean the feature cannot work here)."""
        try:
            return int(self.values.get(key, "0"))
        except ValueError:
            return 0

    def supports(self, key, revision=1):
        return self.revision(key) >= revision

    def tsc_khz(self):
        try:
            return int(self.values.get("tsc_khz", "0"))
        except ValueError:
            return 0

    def missing(self, key, revision, what, debugger="the debugger"):
        """None when the feature is there, else one line saying what requires which oxos_gdb version and what this one is."""
        if self.supports(key, revision):
            return None
        needed = DEBUGGER_FEATURES.get((key, revision), ("1.2.3", key))[0]
        if self.version is not None:
            found = f"this oxos_gdb is {self.version}"
        elif self.values:
            found = "this oxos_gdb is older than 1.2.3"
        else:
            found = "this one did not answer OXOS-FEATURES? or OXOS-SAMPLE info"
        return f"{debugger}: oxos_gdb {needed} or later is required for {what} ({found})"

    def describe(self):
        """The features in words for `xodk doctor`, with the clock OXOS names when it does."""
        if not self.values:
            return "no answer to OXOS-FEATURES? or OXOS-SAMPLE info"
        words = []
        for (key, revision), (_, label) in DEBUGGER_FEATURES.items():
            if self.supports(key, revision) and label not in words:
                words.append(label)
        clock = f", tsc {self.tsc_khz()} kHz" if self.tsc_khz() else ""
        return ", ".join(words or ["no features reported"]) + clock + ("" if self.version else " (no feature list: oxos_gdb before 1.2.3)")


def parse_features_line(text):
    """The keys and values of an `OXOS-FEATURES ...` line in any order, or None when the line is not one."""
    words = text.decode(errors="replace").strip().split()
    if not words or words[0] != "OXOS-FEATURES":
        return None
    values = {}
    for word in words[1:]:
        key, equals, value = word.partition("=")
        if equals and key and key not in values:
            values[key] = value
    return values


debugger_features_cache = {}


def debugger_features(host, port, exchange=None):
    """The debugger at host:port's features: OXOS-FEATURES? on UDP 2161 at its address, up to three tries, else an
    oxos_gdb 1.2.3 probed with OXOS-SAMPLE info (an answer means sample=1 and nothing else). Kept for the session.
    exchange(question, seconds) answers a question (tests): the bytes, or None without an answer."""
    console = f"{host}:{port}"
    try:
        address = socket.gethostbyname(host)
    except OSError:
        return DebuggerFeatures()
    discovery_port = xemu_debugger_discovery_port(console) or DISCOVERY_PORT
    cached = exchange is None
    if cached and (address, discovery_port) in debugger_features_cache:
        return debugger_features_cache[(address, discovery_port)]
    probe = None
    if cached:
        probe = udp_socket()

        def exchange(question, seconds):
            try:
                probe.sendto(question, (address, discovery_port))
                probe.settimeout(seconds)
                answer, _ = probe.recvfrom(2048)
            except OSError:
                return None
            return answer
    try:
        features = None
        for _ in range(3):
            answer = exchange(FEATURES_QUESTION, FEATURE_TRY_SECONDS)
            values = parse_features_line(answer) if answer is not None else None
            if values is not None:
                features = DebuggerFeatures(values, version=values.get("gdb"))
                break
        if features is None:
            features = DebuggerFeatures()
            for _ in range(3):
                answer = exchange(b"OXOS-SAMPLE info", FEATURE_TRY_SECONDS)
                if answer is not None and answer.startswith(b"OXOS-SAMPLE "):
                    features = DebuggerFeatures({"sample": "1"})
                    break
    finally:
        if probe is not None:
            probe.close()
    if cached:
        debugger_features_cache[(address, discovery_port)] = features
    return features


def debugger_udp_address(host, port):
    """The debugger at host:port's UDP address and port (a xemu's forwarded discovery port, else UDP 2161): (address,
    port), or None when host does not resolve."""
    try:
        address = socket.gethostbyname(host)
    except OSError:
        return None
    return address, xemu_debugger_discovery_port(f"{host}:{port}") or DISCOVERY_PORT


# --- The NV2A's registers over UDP (OXOS-NV2A?)

def profile_nv2a_query(address, port, question=b"OXOS-NV2A? tiles", timeout=0.5):
    """Asks the debugger's OXOS-NV2A? query on UDP (address, port) for the GPU's tile and compression registers: the
    answer line, or None when nothing answers (a debugger without nv2a=1)."""
    for _ in range(3):
        try:
            with udp_socket() as probe:
                probe.sendto(question, (address, port))
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    probe.settimeout(max(0.01, deadline - time.monotonic()))
                    try:
                        answer, _ = probe.recvfrom(2048)
                    except OSError:
                        break
                    if answer.startswith(b"OXOS-NV2A "):
                        return answer.decode(errors="replace").strip()
        except OSError:
            pass
    return None


# --- Reading the title's memory without stopping it (OXOS-MEM? / OXOS-MEMW on UDP 2161, contract C2)

MEM_HEADER = re.compile(rb"OXOS-MEM at=([0-9a-fA-F]+) len=(\d+) tsc=([0-9a-fA-F]{16})\n")
MEMW_ANSWER = re.compile(rb"OXOS-MEMW at=([0-9a-fA-F]+) old=([0-9a-fA-F]{8}) new=([0-9a-fA-F]{8})")
MEM_MAX_READ = 1400
# The rate the extension measured as its ceiling (1,000 queries a second sustained); the host stays at or below it.
MEM_MAX_RATE = 1000


class DebuggerMemory:
    """The title's memory through oxos_gdb's OXOS-MEM? and OXOS-MEMW (contract C2, oxos_gdb 1.2.3 on): reads up to
    1,400 bytes a query and writes one aligned 32-bit word below 0x80000000, without stopping the console. Queries are
    paced to at most 1,000 a second."""

    def __init__(self, address, port, timeout=0.5):
        self.address, self.port, self.timeout = address, port, timeout
        self.socket = udp_socket()
        self.socket.settimeout(timeout)
        self.sent = collections.deque(maxlen=MEM_MAX_RATE)

    def close(self):
        self.socket.close()

    def pace(self):
        """Waits when 1,000 queries went out within the last second: the extension's measured ceiling."""
        now = time.monotonic()
        while len(self.sent) == MEM_MAX_RATE and now - self.sent[0] < 1.0:
            time.sleep(1.0 - (now - self.sent[0]))
            now = time.monotonic()
        self.sent.append(now)

    def read(self, address, length):
        """Reads up to length bytes (in queries of at most 1,400) without stopping the console: the bytes read, fewer
        when the range reaches a page that is not readable (empty when the first page is not), or ConnectionError
        without an answer."""
        data = bytearray()
        while len(data) < length:
            want = min(length - len(data), MEM_MAX_READ)
            question = f"OXOS-MEM? {address + len(data):x} {want}".encode()
            answer = None
            for _ in range(3):
                self.pace()
                try:
                    self.socket.sendto(question, (self.address, self.port))
                except OSError:
                    break
                deadline = time.monotonic() + self.timeout
                while time.monotonic() < deadline:
                    try:
                        reply, _ = self.socket.recvfrom(2048)
                    except OSError:
                        break
                    if reply.startswith(b"OXOS-MEM error"):
                        raise ConnectionError(reply.decode(errors="replace"))
                    match = MEM_HEADER.match(reply)
                    if not match:
                        continue
                    at, got = int(match.group(1), 16), int(match.group(2))
                    if at != address + len(data):
                        continue  # a late answer to an earlier question
                    body = reply[match.end():]
                    if len(body) < got:
                        break  # a cut datagram: ask again
                    answer = body[:got]
                    break
                if answer is not None:
                    break
            if answer is None:
                raise ConnectionError(f"no answer to OXOS-MEM? {address + len(data):x} {want}")
            data.extend(answer)
            if len(answer) < want:
                break  # a page that is not readable stops the read
        return bytes(data)

    def write(self, address, value):
        """Writes one aligned 32-bit word below 0x80000000 through OXOS-MEMW: its old value; ConnectionError on an
        error answer or without an answer."""
        if address & 3:
            raise ConnectionError(f"an unaligned word address 0x{address:08x}")
        question = f"OXOS-MEMW {address:x} {value & 0xFFFFFFFF:x}".encode()
        for _ in range(3):
            self.pace()
            try:
                self.socket.sendto(question, (self.address, self.port))
            except OSError:
                break
            deadline = time.monotonic() + self.timeout
            while time.monotonic() < deadline:
                try:
                    reply, _ = self.socket.recvfrom(2048)
                except OSError:
                    break
                if reply.startswith(b"OXOS-MEMW error"):
                    raise ConnectionError(reply.decode(errors="replace"))
                match = MEMW_ANSWER.match(reply)
                if not match:
                    continue
                if int(match.group(1), 16) != address:
                    continue
                return int(match.group(2), 16)
        raise ConnectionError(f"no answer to OXOS-MEMW {address:x}")


THREADS_HEADER = re.compile(rb"OXOS-THREADS from=(\d+) next=(\d+) count=(\d+) tsc=([0-9a-fA-F]{16}) switches=(\d+)\n")
THREAD_LINE = re.compile(rb"t=([0-9a-fA-F]{8})((?: [a-z]+=[^ \n]+)*)\n")


def debugger_threads(address, port, timeout=0.5):
    """The running threads through OXOS-THREADS? on UDP (contract C4a, oxos_gdb 1.2.3 on): {tsc, switches, threads},
    each thread a dict with thread, state, priority, switches, kernelTime, wait, start, stackBase and stackLimit where
    the extension gave them; pages are followed until count=0."""
    threads = []
    tsc = switches = 0
    position = 0
    with udp_socket() as probe:
        probe.settimeout(timeout)
        while len(threads) < 64:
            question = f"OXOS-THREADS? {position}".encode()
            following = position
            parsed = 0
            for _ in range(3):
                try:
                    probe.sendto(question, (address, port))
                except OSError:
                    break
                deadline = time.monotonic() + timeout
                matched = False
                while time.monotonic() < deadline:
                    try:
                        reply, _ = probe.recvfrom(2048)
                    except OSError:
                        break
                    if reply.startswith(b"OXOS-THREADS error"):
                        raise ConnectionError(reply.decode(errors="replace").strip())
                    header = THREADS_HEADER.match(reply)
                    if not header or int(header.group(1)) != position:
                        continue  # not this answer, or a late answer to an earlier page
                    matched = True
                    break
                if matched:
                    break
            if not matched:
                raise ConnectionError(f"no answer to OXOS-THREADS? {position}")
            tsc = int(header.group(4), 16)
            switches = int(header.group(5))
            count = int(header.group(3))
            body = reply[header.end():]
            offset = 0
            for _ in range(count):
                line = THREAD_LINE.match(body, offset)
                if not line:
                    break
                offset = line.end()
                parsed += 1
                tokens = {}
                for token in line.group(2).decode(errors="replace").split():
                    key, equals, value = token.partition("=")
                    if equals:
                        tokens[key] = value
                def number(key, default=None, tokens=tokens):
                    try:
                        return int(tokens[key])
                    except (KeyError, ValueError):
                        return default
                def hexadecimal(key, tokens=tokens):
                    try:
                        return int(tokens[key], 16)
                    except (KeyError, ValueError):
                        return None
                entry = {"thread": int(line.group(1), 16), "state": number("state"), "priority": number("pri"),
                         "switches": number("sw", 0), "kernelTime": number("ktime", 0), "wait": number("wait", 0),
                         "start": hexadecimal("start")}
                stack = tokens.get("stack", "")
                base, dash, limit = stack.partition("-")
                if dash:
                    try:
                        entry["stackBase"] = int(base, 16)
                        entry["stackLimit"] = int(limit, 16)
                    except ValueError:
                        pass
                threads.append(entry)
            following = int(header.group(2))
            if parsed == 0 or count == 0 or following <= position:
                break
            position = following
    return {"tsc": tsc, "switches": switches, "threads": threads}


def profile_merge_threads(name_table, start_snapshot, end_snapshot, code, kernel_symbols=None):
    """The capture's thread table: NameThread's names, and with the debugger's thread list each thread's state,
    priority, switches and kernel milliseconds over the capture (end minus start), named by its start routine's symbol
    when NameThread did not name it."""
    names = {int(entry[0]): entry[1] for entry in (name_table or [])}
    if not end_snapshot or not end_snapshot.get("threads"):
        return name_table
    began = {entry["thread"]: entry for entry in (start_snapshot or {}).get("threads", [])}
    entries, seen = [], set()
    for entry in end_snapshot["threads"]:
        thread = entry["thread"]
        seen.add(thread)
        name = names.get(thread)
        if not name and entry.get("start"):
            start = entry["start"]
            if code.in_code(start):
                name = code.function_of(start)
            elif kernel_symbols is not None:
                name = kernel_symbols.lookup(start)
        if not name:
            name = f"thread {thread:08x}"
        before = began.get(thread, {})
        entries.append([thread, name, entry.get("state"), entry.get("priority"),
                        max(0, entry.get("switches", 0) - before.get("switches", 0)),
                        max(0, entry.get("kernelTime", 0) - before.get("kernelTime", 0))])
    for thread, name in names.items():
        if thread not in seen:
            entries.append([thread, name, None, None, 0, 0])
    return entries


MEMORY_LINE = re.compile(rb"OXOS-MEMORY ([^\n]*)")


def debugger_memory(address, port, timeout=0.5):
    """The memory OXOS holds outside the title through OXOS-MEMORY? on UDP (contract C6): the line's key=value tokens as
    a dict of integers (total, free, kernel, extensions, extension_rings and the extras)."""
    question = b"OXOS-MEMORY?"
    with udp_socket() as probe:
        probe.settimeout(timeout)
        for _ in range(3):
            try:
                probe.sendto(question, (address, port))
            except OSError:
                break
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                try:
                    reply, _ = probe.recvfrom(2048)
                except OSError:
                    break
                if reply.startswith(b"OXOS-MEMORY error"):
                    raise ConnectionError(reply.decode(errors="replace").strip())
                match = MEMORY_LINE.match(reply)
                if not match:
                    continue
                values = {}
                for token in match.group(1).decode(errors="replace").split():
                    key, equals, raw = token.partition("=")
                    if equals:
                        try:
                            values[key] = int(raw)
                        except ValueError:
                            pass
                return values
        raise ConnectionError("no answer to OXOS-MEMORY?")


LOGTIMES_HEADER = re.compile(rb"OXOS-LOGTIMES from=(\d+) next=(\d+) dropped=(\d+) size=(\d+)\n")
LOG_MARK = struct.Struct("<III")  # position in the OXOS-LOG? stream, time-stamp counter low and high words


def debugger_logtimes(address, port, timeout=0.5):
    """The debug text's time stamps through OXOS-LOGTIMES? on UDP (contract C5): [{position, time}] for the marks kept
    (position in the OXOS-LOG? stream and its TSC), pages followed by next until no marks remain; None when the debugger
    does not answer."""
    marks = []
    position = 0
    with udp_socket() as probe:
        probe.settimeout(timeout)
        for _ in range(16):
            question = f"OXOS-LOGTIMES? {position}".encode()
            reply = None
            for _ in range(3):
                try:
                    probe.sendto(question, (address, port))
                except OSError:
                    break
                deadline = time.monotonic() + timeout
                while time.monotonic() < deadline:
                    try:
                        answer, _ = probe.recvfrom(4096)
                    except OSError:
                        break
                    if answer.startswith(b"OXOS-LOGTIMES error"):
                        raise ConnectionError(answer.decode(errors="replace").strip())
                    match = LOGTIMES_HEADER.match(answer)
                    if match:
                        reply = (match, answer)
                        break
                if reply is not None:
                    break
            if reply is None:
                return None if not marks else marks
            match, answer = reply
            first, following = int(match.group(1)), int(match.group(2))
            body = answer[match.end():]
            count = 0
            offset = 0
            while offset + LOG_MARK.size <= len(body):
                mark_position, low, high = LOG_MARK.unpack_from(body, offset)
                marks.append({"position": mark_position, "time": low | (high << 32)})
                offset += LOG_MARK.size
                count += 1
            if count == 0 or following <= max(first, position):
                break
            position = following
            if count < following - first:
                # A short answer (a page boundary that lost records); ask from where it ended.
                position = first + count
    return marks


def debugger_console_log(address, port, first_time, last_time):
    """The debug text pieces whose OXOS-LOGTIMES? marks fall in [first_time, last_time] (TSC ticks): [[time, text], ...]
    read over OXOS-LOG?; None when the debugger has no log times."""
    try:
        marks = debugger_logtimes(address, port)
    except (OSError, ConnectionError):
        return None
    if not marks:
        return []
    entries = []
    with udp_socket() as probe:
        probe.settimeout(0.5)
        for index, mark in enumerate(marks):
            if not (first_time <= mark["time"] <= last_time):
                continue
            following = marks[index + 1]["position"] if index + 1 < len(marks) else None
            answer = ask_log(probe, address, mark["position"], port)
            if not answer:
                continue
            start, following_position, dropped, text = answer
            if dropped or start != mark["position"]:
                continue
            limit = len(text)
            if following is not None and following > mark["position"]:
                limit = min(limit, following - mark["position"])
            piece = text[:limit].decode(errors="replace")
            for line in piece.splitlines():
                if line:
                    entries.append([mark["time"], line])
    return entries


class PmcControl:
    """OXOS-PMC on the debugger's UDP port (contract C3): programs, reads and clears the Pentium III performance
    counters. `set` returns the masked selects and the counters' readings; `info` reads them without changing them."""

    ANSWER = re.compile(r"OXOS-PMC on sel0=([0-9a-fA-F]{8}) sel1=([0-9a-fA-F]{8}) c0=([0-9a-fA-F]{16}) "
                        r"c1=([0-9a-fA-F]{16}) tsc=([0-9a-fA-F]{16})")

    def __init__(self, address, port, timeout=0.5):
        self.address, self.port, self.timeout = address, port, timeout
        self.socket = udp_socket()
        self.socket.settimeout(timeout)
        self.closed = False

    def close(self):
        self.closed = True
        self.socket.close()

    def command(self, text):
        question = f"OXOS-PMC {text}".encode()
        for _ in range(3):
            try:
                self.socket.sendto(question, (self.address, self.port))
            except OSError:
                break
            deadline = time.monotonic() + self.timeout
            while time.monotonic() < deadline:
                try:
                    reply, _ = self.socket.recvfrom(2048)
                except OSError:
                    break
                if not reply.startswith(b"OXOS-PMC "):
                    continue
                line = reply.decode(errors="replace").strip()
                if line.startswith("OXOS-PMC error"):
                    raise ConnectionError(line)
                if line == "OXOS-PMC unsupported":
                    raise ConnectionError("the debugger reports no usable performance counters on this console (OXOS-PMC unsupported)")
                return line
        raise ConnectionError(f"no answer to OXOS-PMC {text}")

    def parse(self, line):
        if line == "OXOS-PMC off":
            return {"on": False}
        match = self.ANSWER.fullmatch(line)
        if not match:
            raise ConnectionError(f"unexpected OXOS-PMC answer: {line}")
        return {"on": True, "sel0": int(match.group(1), 16), "sel1": int(match.group(2), 16), "c0": int(match.group(3), 16),
                "c1": int(match.group(4), 16), "tsc": int(match.group(5), 16)}

    def set(self, select0, select1):
        return self.parse(self.command(f"set {select0:x} {select1:x}"))

    def info(self):
        return self.parse(self.command("info"))

    def off(self):
        if self.closed:
            return
        try:
            self.command("off")
        except (OSError, ConnectionError):
            pass


SWITCHES_HEADER = re.compile(rb"OXOS-SWITCHES from=(\d+) next=(\d+) dropped=(\d+) size=(\d+)\n")
SWITCH_RECORD = struct.Struct("<QIIBBbb")  # time stamp, old thread, new thread, old state, wait reason, old priority, new priority
SWITCH_RECORD_PMC = struct.Struct("<QIIBBbbII")  # then counter 0's and counter 1's low 32 bits at the switch


def decode_switch_answer(answer):
    """One OXOS-SWITCHES? datagram (contract C4b): the header's fields and the whole 20-byte (or 28-byte with pmc)
    records it carried, each (time, old, new, oldState, waitReason, oldPriority, newPriority, counter0, counter1); None
    when it is not a switches answer."""
    match = SWITCHES_HEADER.match(answer)
    if not match:
        return None
    first, following, dropped, size = (int(value) for value in match.groups())
    body = answer[match.end():]
    records = []
    if size in (SWITCH_RECORD.size, SWITCH_RECORD_PMC.size):
        unpack = SWITCH_RECORD.unpack_from if size == SWITCH_RECORD.size else SWITCH_RECORD_PMC.unpack_from
        offset = 0
        while offset + size <= len(body):
            fields = unpack(body, offset)
            if size == SWITCH_RECORD.size:
                fields += (None, None)
            records.append(fields)
            offset += size
    return {"from": first, "next": following, "dropped": dropped, "size": size, "records": records}


class SwitchRecorder:
    """OXOS's thread switch recording (oxos_gdb 1.2.3 on, contract C4b; OXOS-SWITCH and OXOS-SWITCHES? on UDP, nothing
    stopped): started with the capture, its records read on a thread of its own while the capture runs, stopped and read to
    its end."""

    def __init__(self, address, port):
        self.address, self.port = address, port
        self.socket = udp_socket()
        self.socket.settimeout(0.3)
        self.records, self.dropped, self.position = [], 0, None
        self.start_line, self.pmc = None, False
        self.stopping, self.stopped, self.thread = threading.Event(), False, None

    def command(self, text):
        """One OXOS-SWITCH command; its status line (an error line starts with OXOS-SWITCH error), or None after a few
        tries."""
        with udp_socket() as probe:
            probe.settimeout(0.3)
            for _ in range(6):
                probe.sendto(f"OXOS-SWITCH {text}".encode(), (self.address, self.port))
                deadline = time.monotonic() + 0.5
                while time.monotonic() < deadline:
                    try:
                        answer, _ = probe.recvfrom(4096)
                    except socket.timeout:
                        break
                    if answer.startswith(b"OXOS-SWITCH "):
                        return answer.decode(errors="replace").strip()
        return None

    def ask(self):
        """One OXOS-SWITCHES? query; the records it brought are kept. False without an answer."""
        question = b"OXOS-SWITCHES?" + (f" {self.position}".encode() if self.position is not None else b"")
        try:
            self.socket.sendto(question, (self.address, self.port))
        except OSError:
            return False
        deadline = time.monotonic() + 0.3
        while time.monotonic() < deadline:
            try:
                answer, _ = self.socket.recvfrom(4096)
            except socket.timeout:
                return False
            decoded = decode_switch_answer(answer)
            if decoded is None:
                continue
            if self.position is not None and decoded["from"] < self.position:
                continue  # a late answer to an earlier question
            self.dropped = decoded["dropped"]
            self.records.extend(decoded["records"])
            self.position = decoded["next"]
            return True
        return False

    def start(self, pmc=False):
        """Starts the hook (with counter snapshots when pmc) and its reader thread when the debugger answers on; the status
        line, or None without an answer."""
        line = self.command("start pmc" if pmc else "start")
        if line is None:
            return None
        words = line.split()
        status = words[1] if len(words) > 1 else ""
        deadline = time.monotonic() + 1.0
        while status == "starting" and time.monotonic() < deadline:
            time.sleep(0.02)
            next_line = self.command("info")
            if next_line is None:
                break
            line = next_line
            words = line.split()
            status = words[1] if len(words) > 1 else ""
        if status != "on":
            return line
        self.start_line, self.pmc = line, bool(pmc)

        def read():
            while not self.stopping.is_set():
                before = len(self.records)
                if not self.ask() or len(self.records) == before:
                    time.sleep(0.005)
                else:
                    time.sleep(0.002)

        self.thread = threading.Thread(target=read, daemon=True)
        self.thread.start()
        return line

    def close(self):
        if self.socket is not None:
            self.socket.close()
            self.socket = None

    def stop(self):
        """Stops recording, then reads what is left (with a time limit) and closes the socket."""
        if self.stopped:
            return None
        self.stopped = True
        line = self.command("stop")
        self.stopping.set()
        if self.thread is not None:
            self.thread.join(timeout=5)
        deadline = time.monotonic() + 5.0
        while self.socket is not None and time.monotonic() < deadline:
            before = len(self.records)
            if not self.ask() or len(self.records) == before:
                break
        self.close()
        return line


def debugger_status(host, port):
    """The debugger at host:port's status as KEY: VALUE: over UDP when it answers there (nothing stops), else
    `monitor info`, which stops the console for a moment."""
    facts = quiet_status(host, port)
    if facts is not None:
        return facts
    debugger = RemoteDebugger(host, port, timeout=5)
    try:
        debugger.stop()
        text, accepted = debugger.monitor("info")
        debugger.detach()
    finally:
        debugger.close()
    if not accepted:
        raise ConnectionError(f"the debugger did not answer `monitor info` ({text.strip()})")
    return parse_status_line(text)


def status(arguments):
    """What the debugger says, as JSON and in words: the title that runs, whether gdb is attached, whether titles wait
    for gdb at their start."""
    host, port = host_and_port(arguments.debugger or console_setting("XODK_CONSOLE") or fail("name the debugger, HOST[:PORT]"), DEBUGGER_PORT)
    try:
        facts = debugger_status(host, port)
    except (OSError, ConnectionError) as error:
        fail(f"{debugger_name(host, port)} did not answer ({error or 'timed out'})")
    print(json.dumps(facts), flush=True)
    say(f"running: {facts.get('title') or 'nothing the debugger names'} ({facts.get('title_name') or 'no title name'})")
    if "held" not in facts:
        say("its oxos_gdb is older than 1.2.1: no `xodk log`, and a gdb that drops without detaching can leave a title held")
    if facts.get("held") == "1":
        say("the title is held for gdb right now (at its start, or a bug check): attach gdb, or start another title with `xodk deploy --no-wait`")
    if facts.get("waiting") == "1":
        say(f"titles wait for gdb at their first instruction (a black screen until gdb attaches); `xodk monitor {host}:{port} wait off` turns it off")


LOG_HEADER = re.compile(rb"OXOS-LOG from=(\d+) next=(\d+) dropped=(\d+)\n")


def ask_log(probe, address, position, port=DISCOVERY_PORT):
    """One `OXOS-LOG? N` question to the debugger's discovery port: (from, next, dropped, text), or None without an answer.
    Answers to earlier questions that came late (a busy console) are dropped first: read now, their text, older than
    position, would look like a console that started again."""
    probe.setblocking(False)
    try:
        while True:
            probe.recvfrom(2048)
    except OSError:
        pass  # nothing waits (Windows reports an error of its own for a socket that has not sent yet)
    finally:
        probe.settimeout(0.5)
    question = b"OXOS-LOG?" + (f" {position}".encode() if position is not None else b"")
    probe.sendto(question, (address, port))
    deadline = time.monotonic() + 0.5
    while time.monotonic() < deadline:
        try:
            answer, _ = probe.recvfrom(2048)
        except socket.timeout:
            return None
        match = LOG_HEADER.match(answer)
        if match:
            return int(match.group(1)), int(match.group(2)), int(match.group(3)), answer[match.end():]
    return None


class LogOutput:
    """Where the log's text goes: standard output, and with --file a file it is appended to (the debugger's log goes on
    across title restarts, so one file holds a whole session). With --grep only the whole lines that hold the text, with
    --timestamps each line after the PC's time it came at; a line cut between two answers waits for its end."""

    def __init__(self, grep=None, timestamps=False, file=None):
        self.grep = grep.encode() if grep else None
        self.timestamps = timestamps
        self.file = file
        self.pending = bytearray()

    def emit(self, data):
        sys.stdout.buffer.write(data)
        sys.stdout.flush()
        if self.file:
            self.file.write(data)
            self.file.flush()

    def write(self, text):
        if not self.grep and not self.timestamps:
            self.emit(text)
            return
        self.pending += text
        *lines, rest = bytes(self.pending).split(b"\n")
        self.pending[:] = rest
        now = time.time()
        stamp = (time.strftime("%H:%M:%S", time.localtime(now)) + f".{int(now * 1000) % 1000:03d} ").encode()
        for line in lines:
            if self.grep and self.grep not in line:
                continue
            self.emit((stamp if self.timestamps else b"") + line + b"\n")


def xemu_debugger_discovery_port(console):
    """The PC's UDP port forwarded to the debugger's discovery port of the running xemu whose debugger is at console
    (localhost:PORT), or None: through xemu's NAT the log is asked there."""
    for folder in {DEFAULT_XEMU_FOLDER, local_setting("XODK_XEMU_FOLDER") or DEFAULT_XEMU_FOLDER}:
        try:
            status = json.loads((pathlib.Path(folder).expanduser() / "run" / "status.json").read_text())
        except (OSError, ValueError):
            continue
        addresses = status.get("discoveryAddresses") or []
        if status.get("xodk.consoleAddress") == console and len(addresses) > 1:
            return int(addresses[1].rpartition(":")[2])
    return None


def log(arguments):
    """Prints the console's debug text as it comes (the debugger's log ring, OXOS-LOG on UDP 2161; oxos_gdb 1.2.1 on),
    without stopping the title: from now, or from the oldest text kept (--all). Ends after --seconds, when --until's
    text has been printed (exit 0), or on Ctrl-C."""
    console = arguments.debugger or console_setting("XODK_CONSOLE") or fail("name the debugger, HOST[:PORT]")
    host, _ = host_and_port(console, DEBUGGER_PORT)
    try:
        address = socket.gethostbyname(host)
    except OSError as error:
        fail(f"{host}: {error}")
    log_port = xemu_debugger_discovery_port(console) or DISCOVERY_PORT
    deadline = time.monotonic() + arguments.seconds if arguments.seconds else None
    seen = b""
    file = None
    if arguments.file:
        try:
            file = open(arguments.file, "ab")
        except OSError as error:
            fail(f"{arguments.file}: {error}")
    output = LogOutput(arguments.grep, arguments.timestamps, file)
    with udp_socket() as probe:
        probe.settimeout(0.5)
        position = 0 if arguments.all else None
        for _ in range(6):
            first = ask_log(probe, address, position, log_port)
            if first:
                break
        else:
            fail(f"the debugger at {address} does not answer OXOS-LOG on UDP {DISCOVERY_PORT} (it needs OXOS v0.6.9 or later, oxos_gdb 1.2.1)")
        start, position, _, text = first
        if arguments.all:
            output.write(text)
            seen += text
        elif position > start:
            say(f"{position - start} bytes of earlier text are kept: --all prints them too")
        try:
            while deadline is None or time.monotonic() < deadline:
                if arguments.until and arguments.until.encode() in seen:
                    return
                answer = ask_log(probe, address, position, log_port)
                if answer is None:
                    time.sleep(0.2)
                    continue
                start, following, dropped, text = answer
                if start < position and dropped == 0:
                    # A console that started again answers from its oldest text; so does a late answer to an earlier
                    # question that slipped past ask_log's draining. Only a second answer the same way is a restart.
                    again = ask_log(probe, address, position, log_port)
                    if again is None:
                        continue
                    start, following, dropped, text = again
                    if start < position and dropped == 0:
                        say("the console started again; its log goes on from its oldest text")
                elif dropped:
                    say(f"{dropped} bytes of the log were lost before they were read")
                output.write(text)
                seen = (seen + text)[-65536:]
                if not text:
                    time.sleep(0.2)
                position = following
        except KeyboardInterrupt:
            return
    if arguments.until and arguments.until.encode() not in seen:
        fail(f"`{arguments.until}` did not appear within {arguments.seconds:.0f} s")


def monitor(arguments):
    host, port = host_and_port(arguments.debugger, DEBUGGER_PORT)
    # A second try after a moment: right after another connection (a screenshot) the debugger, or xemu's port forward,
    # sometimes does not answer the first one.
    for attempt in range(2):
        try:
            debugger = RemoteDebugger(host, port)
        except OSError as error:
            if attempt:
                fail(f"{debugger_name(host, port)} did not answer ({error or 'timed out'})")
            time.sleep(1)
            continue
        try:
            debugger.stop()
            text, accepted = debugger.monitor(" ".join(arguments.command))
            debugger.detach()
            break
        except (OSError, ConnectionError) as error:
            if attempt:
                fail(f"{debugger_name(host, port)} did not answer ({error or 'timed out'})")
            time.sleep(1)
        finally:
            debugger.close()
    print(text, end="" if text.endswith("\n") or not text else "\n")
    sys.exit(0 if accepted else 1)


LINEAR_VIEW = 0xF0000000  # the GPU's linear view of all memory: tiled buffers read untiled through it
READ_WINDOW = 32  # memory reads in flight at once
PIXEL_FORMATS = {"X8R8G8B8": 4, "R5G6B5": 2, "X1R5G5B5": 2}
LARGEST_RAM_BYTES = 128 * 1024 * 1024  # a debug kit's; a retail console has 64 MB


def parse_display(text, ram_bytes=None):
    """The frame on screen from `monitor display`: (physical, width, height, pitch, format), or None when the display is off."""
    if re.search(r"framebuffer\s+none", text):
        return None
    if re.search(r"framebuffer\s+changing", text):
        raise ValueError("the frame on screen is changing (a video mode change); try again in a moment")
    match = re.search(r"framebuffer\s+(0x[0-9a-fA-F]+)\s+width\s+(\d+)\s+height\s+(\d+)\s+pitch\s+(\d+)\s+format\s+(\w+)", text)
    if not match:
        raise ValueError(f"unexpected answer to `monitor display`: {text.strip()!r}")
    physical, width, height, pitch, pixel_format = match.groups()
    if pixel_format not in PIXEL_FORMATS:
        raise ValueError(f"unknown pixel format {pixel_format}")
    physical, width, height, pitch = int(physical, 16), int(width), int(height), int(pitch)
    # A frame read while the title changes its video mode can name a half-set frame; reading past the end of RAM through
    # the GPU's linear view can lock a console's bus, so only a frame that fits the largest console's RAM is read.
    if not (0 < width <= 1920 and 0 < height <= 1080 and pitch >= width * PIXEL_FORMATS[pixel_format]
            and physical + pitch * height <= (ram_bytes or LARGEST_RAM_BYTES)):
        raise ValueError(f"the frame on screen is changing ({text.strip()!r}); try again in a moment")
    return physical, width, height, pitch, pixel_format


def display_aspect(text):
    """The aspect `monitor display` reports after the frame (oxos_gdb 1.2.2 on): the video output's (`aspect 16:9|4:3`,
    the AV connector's widescreen line) and the console's widescreen setting (`widescreen_setting on|off`), each None
    when not reported."""
    output = re.search(r"\baspect\s+(16:9|4:3)", text)
    setting = re.search(r"\bwidescreen_setting\s+(on|off)", text)
    return (output.group(1) if output else None), (setting.group(1) if setting else None)


def shown_shape(width, height, text, choice="auto"):
    """The aspect ("16:9" or "4:3"), width and height the TV shows a width x height frame at. The screen is 16:9 when
    the output is widescreen or the widescreen setting is on (a 480p output never reports widescreen, though titles that
    follow the setting draw anamorphic), else 4:3; choice "4:3" or "16:9" overrides that. A 16:9 frame (720p) stays as
    it is; a narrower one (480 lines) is widened; a wider one (1080i's frame holds one field, 1920 x 540) is made taller,
    each line twice, as the TV shows it. A 4:3 screen narrows a narrower frame and leaves a wider one."""
    if width * 9 == height * 16:
        return "16:9", width, height
    output, setting = display_aspect(text)
    wide = choice == "16:9" or (choice == "auto" and (output == "16:9" or setting == "on"))
    if width * 9 > height * 16:
        return ("16:9", width, -(-width * 9 // 16)) if wide else ("16:9", width, height)
    return ("16:9", -(-height * 16 // 9), height) if wide else ("4:3", -(-height * 4 // 3), height)


def resample_rows(rows, width, new_width):
    """RGB rows resampled to new_width pixels (linear between the two nearest pixels)."""
    if new_width == width:
        return rows
    taps = []
    for x in range(new_width):
        source = min(max((x + 0.5) * width / new_width - 0.5, 0.0), width - 1.0)
        left = int(source)
        weight = round((source - left) * 256)
        taps.append((left * 3, min(left + 1, width - 1) * 3, weight, 256 - weight))
    resampled = []
    for row in rows:
        out = bytearray(new_width * 3)
        place = 0
        for left, right, weight, rest in taps:
            out[place] = (row[left] * rest + row[right] * weight + 128) >> 8
            out[place + 1] = (row[left + 1] * rest + row[right + 1] * weight + 128) >> 8
            out[place + 2] = (row[left + 2] * rest + row[right + 2] * weight + 128) >> 8
            place += 3
        resampled.append(bytes(out))
    return resampled


def save_screenshot(out, pixels, display, text, choice):
    """Writes the PNG in the shape the TV shows (shown_shape) and returns the facts the tool prints."""
    physical, width, height, pitch, pixel_format = display
    aspect, new_width, new_height = shown_shape(width, height, text, choice)
    rows = resample_rows(rgb_rows(pixels, width, height, pitch, pixel_format), width, new_width)
    # Taller: each line repeated (a field's lines shown twice).
    rows = [rows[line * height // new_height] for line in range(new_height)]
    write_png(out, new_width, new_height, rows)
    output, setting = display_aspect(text)
    return {"path": str(out), "width": new_width, "height": new_height, "aspect": aspect, "frame_width": width, "frame_height": height,
            "format": pixel_format, "output_aspect": output, "widescreen_setting": setting}


def describe_shape(facts):
    """`640 x 480 X8R8G8B8 frame, saved 16:9 (854 x 480; widescreen setting on)` for the tool's message."""
    reasons = [f"output {facts['output_aspect']}"] if facts["output_aspect"] else []
    reasons += [f"widescreen setting {facts['widescreen_setting']}"] if facts["widescreen_setting"] else []
    return (f"{facts['frame_width']} x {facts['frame_height']} {facts['format']} frame, saved {facts['aspect']} ({facts['width']} x {facts['height']}"
            + (f"; {', '.join(reasons)})" if reasons else ")"))


def no_frame_reason(text):
    """Why `monitor display` named no frame: the display is off, or (a debugger that adds the video registers, oxos_gdb
    1.2.2 on) a display is on but the debugger cannot place its frame in this video mode."""
    registers = re.search(r"framebuffer\s+none\s+(\S.*)", text)
    if not registers:
        return "the console's display is off"
    return f"`monitor display`: framebuffer none {registers.group(1).strip()}"


def rgb_rows(pixels, width, height, pitch, pixel_format):
    """The frame's rows as packed RGB bytes."""
    rows = []
    for y in range(height):
        row = pixels[y * pitch:y * pitch + width * PIXEL_FORMATS[pixel_format]]
        out = bytearray(width * 3)
        if pixel_format == "X8R8G8B8":
            out[0::3] = row[2::4]
            out[1::3] = row[1::4]
            out[2::3] = row[0::4]
        else:
            values = struct.unpack(f"<{width}H", row)
            if pixel_format == "R5G6B5":
                red, green, blue = ([(v >> 11) & 31 for v in values], [(v >> 5) & 63 for v in values], [v & 31 for v in values])
                out[0::3] = bytes((r << 3) | (r >> 2) for r in red)
                out[1::3] = bytes((g << 2) | (g >> 4) for g in green)
            else:
                red, green, blue = ([(v >> 10) & 31 for v in values], [(v >> 5) & 31 for v in values], [v & 31 for v in values])
                out[0::3] = bytes((r << 3) | (r >> 2) for r in red)
                out[1::3] = bytes((g << 3) | (g >> 2) for g in green)
            out[2::3] = bytes((b << 3) | (b >> 2) for b in blue)
        rows.append(bytes(out))
    return rows


def write_png(path, width, height, rows):
    """An 8-bit RGB PNG (the PNG specification: signature, IHDR, IDAT of filter-0 rows, IEND)."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    raw = b"".join(b"\0" + row for row in rows)
    png = (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
           + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b""))
    pathlib.Path(path).write_bytes(png)


def read_screen(host, port, title=None):
    """Stops the title, asks the debugger for the frame on screen and reads it: (`monitor display`'s answer, whether it
    was accepted, the frame's bytes or None, the seconds the read took). The title runs on afterwards."""
    debugger = RemoteDebugger(host, port)
    try:
        debugger.stop()
        # The console's RAM (`ram_mb` in the status line, from OXOS's debuggers that name it) bounds the read.
        status_text, _ = debugger.monitor("info")
        if title is not None:
            facts = parse_status_line(status_text)
            if title.lower() not in facts.get("title", "").lower() and title.lower() not in facts.get("title_name", "").lower():
                debugger.detach()
                return status_text, False, None, 0.0
        ram = re.search(r"\bram_mb=(\d+)", status_text)
        text, accepted = debugger.monitor("display")
        display = parse_display(text, int(ram.group(1)) * 1024 * 1024 if ram else None) if accepted and "framebuffer" in text else None
        pixels, seconds = None, 0.0
        if display is not None:
            physical, width, height, pitch, pixel_format = display
            # A reply is `$`, the data (hex: two characters a byte; binary: `b`, the bytes and escapes), `#` and the checksum.
            size, binary = debugger.features()
            chunk = max(256, size - 8 if binary else (size - 8) // 2)
            started = time.monotonic()
            pixels = debugger.read_memory(LINEAR_VIEW + physical, pitch * (height - 1) + width * PIXEL_FORMATS[pixel_format], chunk,
                                          READ_WINDOW, binary)
            seconds = time.monotonic() - started
        debugger.detach()
        return text, accepted, pixels, seconds
    finally:
        debugger.close()


# --- The profiler (xodk::profile in the title, <xodk/profile/profile.hpp>)

PROFILE_STATE_SYMBOL = "xodk_profile_state"
PROFILE_STATE = struct.Struct("<10IQ2I")  # magic, version, eventBytes, capacity, ring, recording, request, requestedRingBytes,
#                                           written, frames, cyclesPerSecond, options, requestedOptions: the title's
#                                           xodk_profile_state_block
# Version 2 adds the pictures of a frame's draws: their memory's address, the bytes taken (each picture a u16 width and
# height, then its RGB565 pixels), the pictures taken and the memory's size.
PROFILE_PICTURES = struct.Struct("<IIII")
# Version 3 adds the stacks' ring (address, slots, stacks written) and the outstanding allocations (address, records,
# allocations made, those without a record, the bytes they asked for).
PROFILE_STACKS = struct.Struct("<8I")
# Version 4 adds the thread names table (address, entry slots): a u32 count, then entries of a thread and 28 bytes of name.
PROFILE_THREADS = struct.Struct("<II")
PROFILE_THREAD_NAME = struct.Struct("<I28s")
# Version 5 adds the debug output's text ring: its address, its size and the bytes written since Start.
PROFILE_LOG = struct.Struct("<III")
# Version 6 adds the rolling-buffer trigger: whether it fired, the slow frame's number, the frame time it fires over
# and the frames recorded after the slow frame.
PROFILE_TRIGGER = struct.Struct("<IIII")
PROFILE_TRIGGER_MS_OFFSET = 132
PROFILE_TRIGGER_AFTER_OFFSET = 136
PROFILE_REQUEST_TRIGGER = 4
# The frame summary ring (version 7): a 64-byte record per frame: end time, frame, event index, frame cycles, GPU wait
# cycles, GPU nanoseconds, draws, free memory, flags (bit 0: over budget).
PROFILE_FRAME_RING = struct.Struct("<III")
PROFILE_FRAME_SUMMARY = struct.Struct("<Q8I6I")
PROFILE_FRAME_SUMMARY_BYTES = 64
PROFILE_FRAME_SUMMARIES = 1024
# Version 8 adds the draw frame interval: the active interval and the request value for it.
PROFILE_DRAW_INTERVAL = struct.Struct("<II")
PROFILE_REQUESTED_DRAW_INTERVAL_OFFSET = 156
PROFILE_REQUEST_DRAW_INTERVAL = 5
# Version 9 adds the allocation call sites (address, entries of 528 bytes) and the memory snapshots ring (address,
# entries of 136 bytes, snapshots written).
PROFILE_PHASE6 = struct.Struct("<5I")
# Version 10 adds the captured frame's draw limit, frame delay and after-trigger choice (effective and requested values).
PROFILE_FRAME_CHOICE = struct.Struct("<6I")
PROFILE_REQUESTED_CAPTURE_DRAWS_OFFSET = 184
PROFILE_REQUESTED_CAPTURE_SKIP_OFFSET = 192
PROFILE_REQUESTED_CAPTURE_TRIGGER_OFFSET = 200
# Version 11 appends the what-if switch words: the mask and call site (written by the host or SetWhatIf) and the frame
# the mask became active in.
PROFILE_WHAT_IF = struct.Struct("<3I")
PROFILE_WHAT_IF_OFFSET = 204
PROFILE_WHAT_IF_SITE_OFFSET = 208
PROFILE_WHAT_IF_ACTIVE_OFFSET = 212
# Version 12 appends the push buffer ring's physical base address and size in bytes.
PROFILE_PUSH_BUFFER = struct.Struct("<2I")
PROFILE_PUSH_BUFFER_BASE_OFFSET = 216
PROFILE_PUSH_BUFFER_SIZE_OFFSET = 220
# The what-if switches (gl.hpp's WHAT_IF_*): id, name, mask bit, what it does, what a drop (or rise) in GPU time means.
WHAT_IF_SWITCHES = (
    ("W1", "one-pixel-scissor", 1 << 0, "scissor every draw to one pixel",
     "what is left is vertex work and state; the drop is fill"),
    ("W2", "tiny-textures", 1 << 1, "sample a 2 x 2 texel area in place of every texture",
     "the drop is texture memory traffic"),
    ("W3", "one-combiner-stage", 1 << 2, "send one combiner stage (texture 0 x primary colour)",
     "the drop is combiner work"),
    ("W4", "anisotropy-off", 1 << 3, "anisotropy 1 on every texture stage",
     "the drop is anisotropic filtering"),
    ("W5", "nearest-filtering", 1 << 4, "nearest filtering without mipmaps",
     "the change compares filter cost; a rise shows mipmaps were helping"),
    ("W6", "depth-culling-off", 1 << 5, "turn depth culling off",
     "the rise is what Z-cull saves"),
    ("W7", "skip-draws", 1 << 6, "drop the draws of the selected call site",
     "the drop is that call site's whole GPU and CPU cost"),
    ("W8", "blending-off", 1 << 7, "send blending disabled",
     "the drop is the cost of reading the colour buffer back"),
)
WHAT_IF_ALIASES = {
    "w1": 0, "1": 0, "scissor": 0, "one-pixel-scissor": 0,
    "w2": 1, "2": 1, "tiny-textures": 1, "tiny-texture": 1, "textures": 1,
    "w3": 2, "3": 2, "combiner": 2, "one-combiner-stage": 2, "combiner-stage": 2,
    "w4": 3, "4": 3, "anisotropy": 3, "anisotropy-off": 3,
    "w5": 4, "5": 4, "nearest": 4, "nearest-filtering": 4, "filtering": 4,
    "w6": 5, "6": 5, "depth-culling": 5, "depth-culling-off": 5, "culling": 5,
    "w7": 6, "7": 6, "skip-draws": 6, "skip": 6,
    "w8": 7, "8": 7, "blend-off": 7, "blending-off": 7, "blend": 7,
}
WHAT_IF_PRIME_SITE = 1  # a call site no draw has (the text starts higher): primes the engine's own GPU frame timing
# A stack copy (StackCopy): the return address, the stack pointer then, the frame pointer, the words copied, then the words.
PROFILE_STACK_COPY = struct.Struct("<IIIHH")
PROFILE_STACK_WORDS = 122
PROFILE_STACK_SLOT_BYTES = 512   # a stack's number and a spare word, then its copy
PROFILE_ALLOCATION_SLOT_BYTES = 520  # address (0: unused), bytes, next, frame, then the copy
PROFILE_ALLOCATION_SLOT_BYTES_V9 = 524  # then also the call site's entry plus 1
# An allocation call site (528 bytes): key (0: unused), allocations, bytes, frees, freed bytes, spare, then its stack copy.
PROFILE_ALLOCATION_SITE = struct.Struct("<6I")
PROFILE_ALLOCATION_SITE_BYTES = 528
# A memory snapshot (136 bytes): time, snapshot, frame, title image, heap used/free/largest/free blocks, GPU heap
# used/reserved/largest/allocs/regions, profiler, free/total memory, heap and GPU free-block histograms (8 each), spare.
PROFILE_MEMORY_SNAPSHOT = struct.Struct("<QII13I8I8II")
PROFILE_MEMORY_SNAPSHOT_BYTES = 136
MEMORY_BUCKET_LABELS = ("<= 256 B", "<= 1 KB", "<= 4 KB", "<= 16 KB", "<= 64 KB", "<= 256 KB", "<= 1 MB", "> 1 MB")
PROFILE_STATE_MAGIC = 0x46525058
PROFILE_EVENT = struct.Struct("<QIIIBBHq")  # time, sequence, thread, name, type, check, extra, value (32 bytes)
PROFILE_REQUEST_OFFSET = 24
PROFILE_REQUESTED_BYTES_OFFSET = 28
PROFILE_REQUEST_FREEZE = 6  # stop recording but keep allocation records and pictures for the capture's read (state v9)
PROFILE_REQUESTED_OPTIONS_OFFSET = 52
PROFILE_OPTION_DRAWS = 1
PROFILE_OPTION_CAPTURE_FRAME = 2
PROFILE_OPTION_PICTURES = 4
PROFILE_OPTION_ALLOCATIONS = 8
PROFILE_OPTION_COUNTERS = 16
PROFILE_REQUEST_SNAPSHOT = 3
# The state groups a draw sent (DRAW_STATE's bits, <xodk/profile/profile.hpp> DrawGroup).
PROFILE_DRAW_GROUPS = ("transform", "texture matrices", "lights", "fog", "texture stages", "combiners", "combiner constants", "raster",
                       "blend", "depth", "stencil", "scissor", "vertex program", "program constants", "viewport", "other")
PROFILE_EVENT_TYPES = {1: "start", 2: "begin", 3: "end", 4: "mark", 5: "count", 6: "frame", 7: "wait_begin", 8: "wait_end",
                       9: "gpu_frame", 10: "gpu_pass", 11: "draw", 12: "draw_parts", 13: "draw_state", 14: "draw_gpu",
                       15: "snapshot", 16: "resource", 17: "resource_shape", 18: "file_begin", 19: "file_end", 20: "draw_picture",
                       21: "draw_setup", 22: "log", 23: "vblank", 24: "frame_counters", 25: "scope_counters",
                       26: "block_begin", 27: "block_end", 28: "file_offset", 29: "frame_budget", 64: "pipeline_combiners", 65: "pipeline_program",
                       66: "draw_pipeline", 67: "draw_sampling", 68: "target", 69: "draw_geometry", 70: "draw_position",
                       71: "frame_position"}
PROFILE_VBLANK_EVENT = 23
PROFILE_FRAME_COUNTERS = 24
PROFILE_SCOPE_COUNTERS = 25
PROFILE_FILE_OFFSET = 28
PROFILE_BLOCK_BEGIN = 26
PROFILE_BLOCK_END = 27
# Counters written at the end of a captured frame for the draws it left unmeasured, by cause.
PROFILE_UNMEASURED_COUNTERS = {"captured frame unmeasured: query": "query", "captured frame unmeasured: slots": "slots",
                               "captured frame unmeasured: collecting": "collecting"}
PROFILE_UNMEASURED_CAUSES = ("query", "slots", "collecting")
PROFILE_DRAW_PRIMITIVES = ("points", "lines", "line loop", "line strip", "triangles", "triangle strip", "triangle fan", "quads",
                           "quad strip", "polygon")
PROFILE_VERTEX_SOURCES = ("buffer", "client arrays", "immediate", "display list")
PROFILE_PROGRAM_KINDS = ("ARB", "NV", "clip-plane variant")
PROFILE_PROGRAM_OUTPUTS = {0: "position", 3: "diffuse", 4: "specular", 5: "fog", 6: "point size", 7: "back diffuse",
                           8: "back specular", 9: "texcoord 0", 10: "texcoord 1", 11: "texcoord 2", 12: "texcoord 3"}
PROFILE_MINIFY_CLASSES = ("nearest", "linear", "mip nearest", "mip linear")
PROFILE_SHADER_MODE_CLASSES = ("none", "plain", "dependent read", "dot product", "cull or clip plane", "depth replace")
PROFILE_SAMPLING_SIZE_CLASSES = (32, 64, 128, 256, 512, 1024, 2048, 4096)
# The profiler's findings: one rules table for the tool, the report, the view and docs/profiler/findings.md. Every
# threshold lives here (the NV2A rules are also read by profile_nv2a_summary through PROFILE_FINDING_DEFAULTS).
def _finding_rule(category, severity, learn, sample, fix, thresholds=None, confidence="measured", capture_more=None):
    rule = {"category": category, "severity": severity, "learn": learn, "sample": sample, "fix": list(fix),
            "thresholds": dict(thresholds or {}), "confidence": confidence}
    if capture_more:
        rule["captureMore"] = capture_more
    return rule


PROFILE_FINDING_RULES = {
    # Frame and bottleneck (the verdict repeats the frame result; these findings add the cause and next step).
    "over_budget": _finding_rule("frame", "low", "docs/profiler.md#frame-timeline", "samples/perf_profiler/draw_calls",
                                 ["Bring the frame under the frame budget; fix the highest-cost finding."],
                                 {"minOverBudgetFrames": 1}),
    "hitches": _finding_rule("frame", "medium", "docs/profiler.md#frame-timeline", "samples/perf_profiler/file_stalls",
                             ["Find the slow frame's span, wait or file call; see docs/profiler.md."],
                             {"minLongestOverBudgetRatio": 1.5, "minLongestOverBudgetMs": 2.0, "maxOverBudgetShare": 0.2},
                             capture_more="bin/xodk profile capture --for hitch"),
    "headroom": _finding_rule("frame", "info", "docs/profiler.md#frame-timeline", "samples/perf_profiler/file_stalls",
                              ["The frame is under budget; spend the headroom on the title or keep it as margin."],
                              {"maxAverageBudgetRatio": 0.75}),
    "cpu_bound": _finding_rule("bottleneck", "medium", "docs/profiler.md#how-you-use-it", "samples/perf_profiler/cpu_hot_function",
                               ["Use the CPU, spans and draw tables to find the line that fills the frame."],
                               {"maxSwapWaitShare": 0.25, "minGpuShare": 0.75}, confidence="inferred",
                               capture_more="bin/xodk profile capture --for draws"),
    "gpu_bound": _finding_rule("bottleneck", "medium", "docs/profiler.md#gpu-frame", "samples/perf_profiler/gpu_overdraw",
                               ["Capture a GPU frame (--for gpu) and inspect its passes and most expensive draws."],
                               {"minSwapWaitShare": 0.25, "minGpuShare": 0.75}, confidence="inferred",
                               capture_more="bin/xodk profile capture --for gpu"),
    "push_buffer_waits": _finding_rule("bottleneck", "medium", "docs/profiler.md#draw-calls", "samples/perf_profiler/draw_calls",
                                       ["Reserve larger push buffer blocks or raise gpu::SetPushBufferSize."],
                                       {"minWaitsPerFrame": 0.5, "minMsPerFrame": 0.5}),
    "staging_waits": _finding_rule("bottleneck", "medium", "docs/profiler.md#draw-calls", "samples/perf_profiler/draw_calls",
                                   ["Put static arrays in vertex buffer objects, or enlarge the staging ring."],
                                   {"minWaitsPerFrame": 0.5, "minMsPerFrame": 0.5}),
    # CPU and threads.
    "span_dominates": _finding_rule("cpu", "high", "docs/profiler.md#spans", "samples/perf_profiler/cpu_hot_function",
                                    ["Move the work out of the dominant span or narrow it with nested spans."],
                                    {"minSelfMsPerFrame": 1.0, "minShare": 0.3}),
    "hot_function": _finding_rule("cpu", "medium", "docs/profiler.md#cpu-sampling", "samples/perf_profiler/cpu_hot_function",
                                  ["Open the function in the source lines table and cut the hottest line."],
                                  {"minShare": 0.3, "minSamples": 50}, capture_more="bin/xodk profile capture --for cpu"),
    "hot_line": _finding_rule("cpu", "medium", "docs/profiler.md#cpu-sampling", "samples/perf_profiler/cpu_hot_function",
                              ["Change the hottest title source line; check the disassembly for the instruction."],
                              {"minShare": 0.3}, capture_more="bin/xodk profile capture --for cpu"),
    "kernel_time": _finding_rule("cpu", "medium", "docs/profiler.md#cpu-sampling", "samples/perf_profiler/audio_thread",
                                 ["Reduce kernel calls in the frame: buffered I/O, fewer locks and sleeps."],
                                 {"minShare": 0.1}, capture_more="bin/xodk profile capture --for cpu"),
    "worker_thread_load": _finding_rule("cpu", "medium", "docs/profiler.md#threads-and-waits", "samples/perf_profiler/audio_thread",
                                        ["Move or reduce the work on the worker thread; check that it does not starve the main thread."],
                                        {"minThreadShare": 0.35}, confidence="inferred",
                                        capture_more="bin/xodk profile capture --for cpu"),
    "lock_contention": _finding_rule("threads", "high", "docs/profiler.md#threads-and-waits", "",
                                     ["Shrink the critical section or hand work to the other thread through a queue."],
                                     {"minMsPerFrame": 0.5}),
    "preempted_span": _finding_rule("threads", "low", "docs/profiler.md#threads-and-waits", "",
                                    ["Raise the span thread's priority or shorten the preempting higher-priority work."],
                                    {"minPreemptMsPerFrame": 0.5}, confidence="inferred"),
    "sleep_in_frame": _finding_rule("threads", "low", "docs/profiler.md#threads-and-waits", "samples/perf_profiler/file_stalls",
                                    ["Move sleeps off the frame path; wait on the object that completes the work."],
                                    {"minMsPerFrame": 0.5}),
    # Draw submission.
    "immediate_mode_draws": _finding_rule("draws", "high", "docs/profiler.md#draw-calls", "samples/perf_profiler/draw_calls",
                                          ["Put static geometry in vertex buffer objects.", "Sort draws by texture and set state once."],
                                          {"minDrawsPerFrame": 20, "minShare": 0.5, "minMsPerFrame": 0.5},
                                          capture_more="bin/xodk profile capture --for draws"),
    "state_resent_per_draw": _finding_rule("draws", "medium", "docs/profiler.md#draw-calls", "samples/perf_profiler/draw_calls",
                                           ["Group draws by material: set each kind of state once, then draw its batches."],
                                           {"minGroupShare": 0.8, "minDrawsPerFrame": 10, "minMsPerFrame": 0.5},
                                           capture_more="bin/xodk profile capture --for draws"),
    "combiner_setups_built": _finding_rule("draws", "medium", "docs/profiler.md#draw-calls", "samples/perf_profiler/nv2a_pipeline",
                                           ["Use one texture base format and keep the set-ups' keys equal."],
                                           {"minBuiltPerFrame": 4, "minShareOfDraws": 0.5}, capture_more="bin/xodk profile capture --for draws"),
    "client_arrays_staged": _finding_rule("draws", "medium", "docs/profiler.md#draw-calls", "samples/perf_profiler/draw_calls",
                                          ["Put static geometry in vertex buffer objects instead of client arrays."],
                                          {"minKilobytesPerFrame": 64, "minMsPerFrame": 0.5},
                                          capture_more="bin/xodk profile capture --for draws"),
    # GPU.
    "overdraw": _finding_rule("gpu", "high", "docs/profiler.md#gpu-frame", "samples/perf_profiler/gpu_overdraw",
                              ["Draw opaque geometry front to back, merge full-screen passes and draw the sky last."],
                              {"minOverdraw": 3.0}, capture_more="bin/xodk profile capture --for gpu"),
    "costly_draw_few_pixels": _finding_rule("gpu", "medium", "docs/profiler.md#gpu-frame", "samples/perf_profiler/gpu_overdraw",
                                            ["Cut the draw's vertex program, texture reads or state; use what-if W1/W2/W4 to isolate it."],
                                            {"minGpuMs": 1.0, "maxPixelsShare": 0.25}, capture_more="bin/xodk profile capture --for gpu"),
    "full_screen_passes": _finding_rule("gpu", "medium", "docs/profiler.md#gpu-frame", "samples/perf_profiler/gpu_overdraw",
                                        ["Merge full-screen passes into one, or render effects into a smaller target."],
                                        {"minFullScreenDraws": 4, "minGpuMs": 0.5, "pixelShare": 0.9},
                                        capture_more="bin/xodk profile capture --for gpu"),
    # Memory.
    "leak": _finding_rule("memory", "high", "docs/profiler.md#memory", "samples/perf_profiler/memory",
                          ["Free the blocks allocated by the leaking site, or reuse a pool."],
                          {"minOutstandingBytes": 65536, "minFreeDropBytes": 1048576, "minHeapGrowthBytes": 1048576},
                          capture_more="bin/xodk profile capture --for memory"),
    "allocation_churn": _finding_rule("memory", "medium", "docs/profiler.md#memory", "samples/perf_profiler/memory",
                                      ["Allocate once or from a pool instead of every frame."],
                                      {"minAllocationsPerFrame": 100, "minBytesPerFrame": 65536},
                                      capture_more="bin/xodk profile capture --for memory"),
    "fragmentation": _finding_rule("memory", "medium", "docs/profiler.md#memory", "samples/perf_profiler/memory",
                                   ["Allocate the persistent large blocks up front, or reuse them."],
                                   {"minFreeBytes": 65536, "maxLargestShare": 0.25, "minFreeBlocks": 20}),
    "uncompressed_textures": _finding_rule("memory", "medium", "docs/profiler.md#memory", "samples/perf_profiler/memory",
                                           ["Compress textures to DXT1/DXT5 with a mip chain (XODK_TEXTURES)."],
                                           {"minTextureBytes": 262144}),
    "textures_without_mipmaps": _finding_rule("memory", "medium", "docs/profiler.md#memory", "samples/perf_profiler/memory",
                                              ["Mipmap static textures; use a power-of-two swizzled texture."],
                                              {"minSide": 256}),
    # I/O.
    "file_io_in_frame": _finding_rule("io", "high", "docs/profiler.md#file-io-and-hitches", "samples/perf_profiler/file_stalls",
                                      ["Load the file before the frame, behind the splash, into memory."],
                                      {"minCallMs": 2.0, "minPerFrameMs": 0.5}, capture_more="bin/xodk profile capture --for hitch"),
    "small_reads": _finding_rule("io", "medium", "docs/profiler.md#file-io-and-hitches", "samples/perf_profiler/file_stalls",
                                 ["Read in large blocks with the C library's buffered I/O or a bigger buffer."],
                                 {"maxBytesPerRead": 4096, "minReads": 5, "minMs": 1.0}),
    "long_seeks": _finding_rule("io", "medium", "docs/profiler.md#file-io-and-hitches", "samples/perf_profiler/file_stalls",
                                ["Read a file sequentially or keep its small tail in memory."],
                                {"minSeekBytes": 65536}),
    # Audio.
    "software_mixing_cost": _finding_rule("audio", "high", "docs/profiler.md#audio", "samples/perf_profiler/audio_thread",
                                          ["Use APU voices or a lookup table instead of per-sample libm calls."],
                                          {"minMsPerFrame": 4.0}),
    "stream_underruns": _finding_rule("audio", "medium", "docs/profiler.md#audio", "samples/perf_profiler/audio_thread",
                                      ["Feed the stream earlier or increase the buffered milliseconds."],
                                      {"minDryMarks": 1, "minBufferedMs": 5.0}),
    # Hardware counters.
    "cache_misses": _finding_rule("counters", "high", "docs/profiler.md#hardware-counters", "samples/perf_profiler/cache_misses",
                                  ["Pack hot data densely; avoid large strides and pointer chasing."],
                                  {"minLinesPerMs": 15000.0}, confidence="inferred"),
    "branch_mispredictions": _finding_rule("counters", "medium", "docs/profiler.md#hardware-counters", "",
                                           ["Make branches predictable or use branchless arithmetic."],
                                           {"minRatePer1000": 10.0}, confidence="inferred"),
    "float_assists": _finding_rule("counters", "medium", "docs/profiler.md#hardware-counters", "",
                                   ["Flush denormals to zero or add a small bias so values stay normal."],
                                   {"minRatePer1000": 1.0}, confidence="inferred"),
    "partial_register_stalls": _finding_rule("counters", "medium", "docs/profiler.md#hardware-counters", "",
                                             ["Write full registers; avoid partial-register writes before reads."],
                                             {"minRatePerMs": 1.0}, confidence="inferred"),
    # Capture quality (printed before performance findings).
    "ring_overflowed": _finding_rule("capture", "high", "docs/profiler.md#file-io-and-hitches", "samples/perf_profiler/file_stalls",
                                     ["Capture with --for hitch/--stream or raise --ring-bytes."],
                                     {"minLost": 1}, capture_more="bin/xodk profile capture --for hitch"),
    "events_out_of_time": _finding_rule("capture", "high", "docs/profiler/reference/messages.md", "",
                                        ["Take the capture again. A title short of memory may have no room for a draws "
                                         "capture's 16 MB ring: free memory in the title or pass --ring-bytes."],
                                        {"minApartMs": 100}, capture_more="bin/xodk profile capture --for quick"),
    "stacks_truncated": _finding_rule("capture", "medium", "docs/profiler.md#cpu-sampling", "samples/perf_profiler/cache_misses",
                                      ["Raise --sample-depth or --sample-scan."],
                                      {"minCutShare": 0.05}, capture_more="bin/xodk profile capture --for cpu --sample-depth 64"),
    "timings_from_xemu": _finding_rule("capture", "info", "docs/profiler.md#how-you-use-it", "", ["Take timing captures on a console."], {}),
    "symbols_mismatch": _finding_rule("capture", "high", "docs/profiler/reference/messages.md", "",
                                      ["Use the main.exe from the running build."], {}),
    "feature_missing": _finding_rule("capture", "info", "docs/profiler/reference/messages.md", "",
                                     ["Use a current OXOS debugger; xodk doctor shows what this console supports."], {}),
    # NV2A pipeline findings (from the --draws records; converted to the unified list below).
    "nv2a_dead_combiner_stage": _finding_rule("nv2a", "high", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                              ["Remove stages whose outputs nothing reads."], {}),
    "nv2a_texture_bound_unread": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                               ["Disable unused texture units."], {}),
    "nv2a_long_combiner_setup": _finding_rule("nv2a", "high", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                              ["Merge passes into fewer general stages."],
                                              {"longStageCount": 4, "longStageMinPixels": 10000}),
    "nv2a_anisotropy_on": _finding_rule("nv2a", "high", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                        ["Leave anisotropic filtering off unless the surface needs it."], {}),
    "nv2a_texture_no_mipmaps": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                             ["Mipmap minified textures."], {"largeTextureSizeClass": 3}),
    "nv2a_linear_texture": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                         ["Use power-of-two swizzled textures."], {"linearTextureSizeClass": 2}),
    "nv2a_texture_shader_unused": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                                ["Disable texture shader stages whose result nothing reads."], {}),
    "nv2a_clip_planes_take_stages": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                                  ["Use vertex-program clipping or fewer clip planes."], {}),
    "nv2a_heavy_vertex_load": _finding_rule("nv2a", "high", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                            ["Shorten vertex programs; reduce vertices or lights."],
                                            {"heavyProgramLoad": 2000000, "heavyLightingLoad": 20000}),
    "nv2a_depth_culling_off": _finding_rule("nv2a", "high", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                            ["Use a tiled Z24S8 depth buffer and keep depth culling on."], {}),
    "nv2a_unmeasured_draws": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                           ["Shorten the captured frame or raise --frame-draws."], {}, confidence="measured"),
    "nv2a_depth_only_clear": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                           ["Clear depth and stencil together."], {}),
    "nv2a_always_depth_write": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                             ["Avoid GL_ALWAYS with depth writes on large surfaces."],
                                             {"alwaysDepthMinPixels": 10000}),
    "nv2a_unindexed_triangles": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                              ["Index the mesh with glDrawElements or glDrawRangeElements."],
                                              {"largeMeshVertices": 1000}),
    "nv2a_fat_vertices": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                       ["Compact vertex formats; fewer attributes."],
                                       {"largeMeshVertices": 1000, "fatVertexBytes": 32}),
    "nv2a_vertex_cache_order": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                             ["Reorder indices for the post-transform vertex cache."],
                                             {"largeMeshVertices": 1000, "vertexCacheMissRatio": 1.5}),
    "nv2a_target_not_cullable": _finding_rule("nv2a", "medium", "docs/profiler.md#nv2a-pipeline", "samples/perf_profiler/nv2a_pipeline",
                                              ["Use a tiled Z24S8 depth buffer."], {}),
}
PROFILE_FINDING_MEANINGS = {
    'over_budget': 'One or more frames ran longer than the frame budget.',
    'hitches': 'The longest frame is a spike well above the budget while most frames stay within it.',
    'headroom': 'The average frame is well under budget and no frame missed it.',
    'cpu_bound': 'Frames miss budget while the CPU is busy and the CPU waits little for the GPU.',
    'gpu_bound': 'The GPU frame time or the swap wait is close to the frame time while frames miss budget.',
    'push_buffer_waits': 'The CPU waits for room in the GPU push buffer during the frame.',
    'staging_waits': 'The CPU waits for room in the array staging ring during the frame.',
    'span_dominates': 'One named span takes a large share of the frame with its own work (self time).',
    'hot_function': 'One function carries a large share of CPU samples.',
    'hot_line': 'One title source line carries a large share of the thread samples.',
    'kernel_time': 'The kernel runs for a significant share of sampled time.',
    'worker_thread_load': 'A non-main thread carries a large share of CPU samples.',
    'lock_contention': 'Threads block on critical sections or mutexes for measurable time a frame.',
    'preempted_span': 'Higher-priority threads preempt spans for measurable time a frame.',
    'sleep_in_frame': 'Frame-path code sleeps for measurable time a frame.',
    'immediate_mode_draws': 'Many draws each frame use immediate mode or other non-buffer vertex submission.',
    'state_resent_per_draw': 'Most draws resend one group of GL state (for example texture stages or blend).',
    'combiner_setups_built': 'Many NV2A combiner set-ups are built each frame compared with the draw count.',
    'client_arrays_staged': 'Client vertex arrays are copied into the staging ring each frame.',
    'overdraw': 'The captured frame writes many more pixels than the screen has.',
    'costly_draw_few_pixels': 'A draw with a small pixel footprint takes a large GPU time.',
    'full_screen_passes': 'Several draws fill the whole screen in the captured frame.',
    'leak': 'Memory remains allocated at the end, or free memory falls and heap use rises over the capture.',
    'allocation_churn': 'Heap allocations and frees happen at a high rate every frame.',
    'fragmentation': 'A large free total is spread over small blocks so allocation request sizing suffers.',
    'uncompressed_textures': 'Large textures use an uncompressed colour format.',
    'textures_without_mipmaps': 'Large textures have a single mip level.',
    'file_io_in_frame': 'A file call of several milliseconds runs inside a frame, often the slowest frame.',
    'small_reads': 'A file is read many times in small blocks.',
    'long_seeks': 'File access jumps large distances within a file.',
    'software_mixing_cost': 'Software audio mixing takes a measurable share of a frame on its span.',
    'stream_underruns': 'An audio stream ran dry or stayed near empty.',
    'cache_misses': 'L1 or L2 cache line fills run at a high rate.',
    'branch_mispredictions': 'Retired branches mispredict at a high rate per thousand instructions.',
    'float_assists': 'Floating-point microcode assists run at a high rate (denormals, unsupported values).',
    'partial_register_stalls': 'The processor stalls on partial-register writes/reads at a high rate.',
    'ring_overflowed': 'The event ring overwrote events before the capture fetched them.',
    'events_out_of_time': "The title's events and the debugger's CPU samples or thread switches come from different times, so their lanes do not line up.",
    'stacks_truncated': 'A significant share of CPU stacks stopped before reaching the outermost function.',
    'timings_from_xemu': 'The capture comes from xemu, so timings describe the host PC and only counts, bytes, pixels and static facts are valid.',
    'symbols_mismatch': 'CPU stacks were recorded but could not be named because symbols do not match the running build.',
    'feature_missing': 'Some optional data could not be recorded because the console debugger or kernel lacks the feature.',
    'nv2a_dead_combiner_stage': 'A combiner stage output is read by nothing (dead or copy-only stage).',
    'nv2a_texture_bound_unread': 'A texture unit is bound or enabled but no stage reads it.',
    'nv2a_long_combiner_setup': 'A long combiner set-up runs on a large surface.',
    'nv2a_anisotropy_on': 'Anisotropic filtering is enabled on a sampled texture.',
    'nv2a_texture_no_mipmaps': 'A minified large texture has no mipmaps.',
    'nv2a_linear_texture': 'A large texture uses a linear (non-swizzled) layout.',
    'nv2a_texture_shader_unused': 'A texture shader stage contributes nothing to the output.',
    'nv2a_clip_planes_take_stages': 'Clip planes consume combiner or vertex stages.',
    'nv2a_heavy_vertex_load': 'Vertex program work per frame is high.',
    'nv2a_depth_culling_off': 'The render target cannot use NV2A depth culling (reason listed).',
    'nv2a_unmeasured_draws': 'Some draws in the captured frame have no GPU time measurement.',
    'nv2a_depth_only_clear': 'A depth-only clear after stencil was written costs extra work.',
    'nv2a_always_depth_write': 'GL_ALWAYS with depth writes draws a large surface.',
    'nv2a_unindexed_triangles': 'A large mesh is drawn without indexed elements.',
    'nv2a_fat_vertices': 'A large mesh uses wide vertices.',
    'nv2a_vertex_cache_order': 'A large indexed mesh misses the post-transform vertex cache often.',
    'nv2a_target_not_cullable': 'A render target depth buffer cannot be culled.',
}
for _finding_id, _means in PROFILE_FINDING_MEANINGS.items():
    if _finding_id in PROFILE_FINDING_RULES:
        PROFILE_FINDING_RULES[_finding_id]["means"] = _means

# The NV2A thresholds, derived from their rules (finding_settings overrides these for one report).
PROFILE_FINDING_DEFAULTS = {}
for _rule in PROFILE_FINDING_RULES.values():
    if _rule["category"] == "nv2a":
        PROFILE_FINDING_DEFAULTS.update(_rule["thresholds"])
# The events whose name field holds an object address (not a names index or a string): BLOCK_BEGIN and BLOCK_END.
PROFILE_OBJECT_EVENTS = (PROFILE_BLOCK_BEGIN, PROFILE_BLOCK_END)
# What a thread is blocked on (BLOCK_BEGIN and BLOCK_END extra, BlockKind in profile.hpp).
PROFILE_BLOCK_KINDS = ("sleep", "critical section", "event", "semaphore", "mutex", "thread join", "other")
# Pentium III performance counter events (contract C3; codes and unit masks from Intel's published P6 event list):
# name: event code, unit mask, allowed counters, one-line meaning.
PROFILE_COUNTER_EVENTS = {
    "INST_RETIRED": (0xC0, 0x00, (0, 1), "instructions retired"),
    "CPU_CLK_UNHALTED": (0x79, 0x00, (0, 1), "cycles not halted"),
    "DCU_LINES_IN": (0x45, 0x00, (0, 1), "lines brought into the L1 data cache (data misses)"),
    "DCU_MISS_OUTSTANDING": (0x48, 0x00, (0, 1), "cycles an L1 data miss was outstanding"),
    "IFU_IFETCH_MISS": (0x81, 0x00, (0, 1), "L1 instruction fetch misses"),
    "ITLB_MISS": (0x85, 0x00, (0, 1), "instruction TLB misses"),
    "L2_LINES_IN": (0x24, 0x00, (0, 1), "lines brought into the L2 cache (L2 misses)"),
    "L2_RQSTS": (0x2E, 0x0F, (0, 1), "L2 requests"),
    "BUS_TRAN_MEM": (0x6F, 0x00, (0, 1), "memory bus transactions"),
    "BUS_DRDY_CLOCKS": (0x62, 0x00, (0, 1), "bus busy cycles"),
    "BR_INST_RETIRED": (0xC4, 0x00, (0, 1), "branches retired"),
    "BR_MISS_PRED_RETIRED": (0xC5, 0x00, (0, 1), "mispredicted branches retired"),
    "BTB_MISSES": (0xE2, 0x00, (0, 1), "branch target buffer misses"),
    "RESOURCE_STALLS": (0xA2, 0x00, (0, 1), "cycles stalled on a full buffer"),
    "PARTIAL_RAT_STALLS": (0xD2, 0x00, (0, 1), "partial-register stalls"),
    "LD_BLOCKS": (0x03, 0x00, (0, 1), "loads blocked by an earlier store"),
    "MISALIGN_MEM_REF": (0x05, 0x00, (0, 1), "misaligned memory references"),
    "FP_ASSIST": (0x11, 0x00, (1,), "denormals and other microcode assists (counter 1 only)"),
    "FP_MMX_TRANS": (0xCC, 0x00, (0, 1), "transitions between MMX and x87 (unit mask 0 or 1)"),
    "EMON_KNI_PREF_MISS": (0x4B, 0x00, (0, 1), "SSE prefetches that missed"),
    "HW_INT_RX": (0xC8, 0x00, (0, 1), "hardware interrupts received"),
}
PROFILE_COUNTER_PRESETS = {
    "cache": ("DCU_LINES_IN", "L2_LINES_IN"),
    "branches": ("BR_INST_RETIRED", "BR_MISS_PRED_RETIRED"),
    "ipc": ("INST_RETIRED", "CPU_CLK_UNHALTED"),
    "stalls": ("RESOURCE_STALLS", "PARTIAL_RAT_STALLS"),
    "float": ("FP_MMX_TRANS", "FP_ASSIST"),
    "bus": ("BUS_TRAN_MEM", "BUS_DRDY_CLOCKS"),
}


def profile_counter_setup(specification):
    """(event names, [select0, select1]) for `--counters PRESET|EVENT,EVENT`: the two events to count, and the select
    values for OXOS-PMC set (event, unit mask, and bits 16 and 17 for user and ring 0 counting; all code is ring 0)."""
    text = specification.strip()
    if text.lower() in PROFILE_COUNTER_PRESETS:
        names = PROFILE_COUNTER_PRESETS[text.lower()]
    else:
        chosen = [part.strip() for part in text.split(",")]
        if len(chosen) != 2 or any(not part for part in chosen):
            fail(f"--counters {specification}: give a preset ({', '.join(sorted(PROFILE_COUNTER_PRESETS))}) or two events, EVENT,EVENT "
                 "(`xodk profile counters` lists them)")
        upper = {name.upper(): name for name in PROFILE_COUNTER_EVENTS}
        names = tuple(upper.get(part.upper()) or fail(f"unknown counter event {part!r} (`xodk profile counters` lists them)") for part in chosen)
    def select(name):
        code, mask, _, _ = PROFILE_COUNTER_EVENTS[name]
        return code | (mask << 8) | 0x00030000
    allowed0 = PROFILE_COUNTER_EVENTS[names[0]][2]
    allowed1 = PROFILE_COUNTER_EVENTS[names[1]][2]
    if 0 in allowed0 and 1 in allowed1:
        return names, [select(names[0]), select(names[1])]
    if 0 in allowed1 and 1 in allowed0:
        return (names[1], names[0]), [select(names[1]), select(names[0])]
    fail(f"counter events {names[0]} and {names[1]} cannot share the two counters: "
         + ", ".join(f"{name} may use counter {' or '.join(str(index) for index in PROFILE_COUNTER_EVENTS[name][2])}" for name in names))


def profile_counters(arguments):
    """Prints the Pentium III counter events and presets `--counters` takes."""
    print("Pentium III performance counters (OXOS-PMC; ring 0 counting, bit 22 enables them):")
    print(f"  {'name':<24} {'code':>6} {'mask':>6}  counter  meaning")
    for name, (code, mask, counters, meaning) in PROFILE_COUNTER_EVENTS.items():
        print(f"  {name:<24} 0x{code:02X}   0x{mask:02X}    {', '.join(str(index) for index in counters):<7}  {meaning}")
    print("presets: " + ", ".join(f"{name}={','.join(events)}" for name, events in PROFILE_COUNTER_PRESETS.items()))
PROFILE_LOG_EVENT = 22
# The events whose name field holds a draw's sequence number, not a name's address.
PROFILE_DRAW_LINKS = (14, 20)
# The events whose name field holds a number of its own (a combiner set-up's, a program's) or nothing, not a name's
# address or index: PIPELINE_COMBINERS, PIPELINE_PROGRAM, DRAW_PIPELINE, DRAW_SAMPLING.
PROFILE_PIPELINE_COMBINERS = 64
PROFILE_PIPELINE_PROGRAM = 65
PROFILE_DRAW_PIPELINE = 66
PROFILE_DRAW_SAMPLING = 67
PROFILE_TARGET = 68
PROFILE_DRAW_GEOMETRY = 69
PROFILE_DRAW_POSITION = 70
PROFILE_FRAME_POSITION = 71
PROFILE_RAW_NAME_EVENTS = (PROFILE_PIPELINE_COMBINERS, PROFILE_PIPELINE_PROGRAM, PROFILE_DRAW_PIPELINE, PROFILE_DRAW_SAMPLING,
                           PROFILE_TARGET, PROFILE_DRAW_GEOMETRY, PROFILE_DRAW_POSITION, PROFILE_FRAME_POSITION)
PROFILE_TARGET_COLOR_FORMATS = ("none", "RGB565", "RGB555", "RGBA8888", "RGB888", "RGBA4444", "other")
PROFILE_TARGET_DEPTH_FORMATS = ("none", "Z16", "Z24S8")
PROFILE_TARGET_DEPTH_SOURCES = ("none", "window", "multisampled", "renderbuffer", "depth texture")
# The events whose name field holds the address of code: a draw's call site, the call that made a resource.
PROFILE_DRAW = 11
PROFILE_RESOURCE_SHAPE = 17
PROFILE_CODE_NAMES = (PROFILE_DRAW, PROFILE_RESOURCE_SHAPE)
PROFILE_FILE_BEGIN = 18
PROFILE_FILE_OPERATIONS = ("open", "read", "write", "seek")
# The GL formats and buffer usages a resource inventory names (the rest are shown as numbers).
PROFILE_FORMATS = {1: "1 component", 2: "2 components", 3: "RGB", 4: "RGBA", 0x1902: "DEPTH_COMPONENT", 0x1906: "ALPHA", 0x1907: "RGB",
                   0x1908: "RGBA", 0x1909: "LUMINANCE", 0x190A: "LUMINANCE_ALPHA", 0x803C: "ALPHA8", 0x8040: "LUMINANCE8",
                   0x8045: "LUMINANCE8_ALPHA8", 0x8050: "RGB5", 0x8051: "RGB8", 0x8056: "RGBA4",
                   0x8057: "RGB5_A1", 0x8058: "RGBA8", 0x80E1: "BGRA", 0x81A5: "DEPTH_COMPONENT16", 0x81A6: "DEPTH_COMPONENT24",
                   0x83F0: "DXT1", 0x83F1: "DXT1 (alpha)", 0x83F2: "DXT3", 0x83F3: "DXT5", 0x88F0: "DEPTH24_STENCIL8",
                   0x88E0: "stream draw", 0x88E4: "static draw", 0x88E8: "dynamic draw", 0x8D62: "RGB565"}
# The event whose name field holds a draw's sequence number, not a name's address.
PROFILE_DRAW_GPU = 14
PROFILE_NAME_BYTES = 128


def find_profile_symbol(symbols):
    """The address of the title's xodk_profile_state in its main.exe (llvm-nm); None when it has none."""
    clang = find_llvm_21()
    if clang is None:
        fail("LLVM 21 is needed to read the title's symbols (`xodk doctor` says how)")
    nm = clang.parent / "llvm-nm"
    try:
        listing = subprocess.run([str(nm), str(symbols)], capture_output=True, text=True, timeout=60)
    except (OSError, subprocess.TimeoutExpired) as error:
        fail(f"llvm-nm could not read {symbols}: {error}")
    for line in listing.stdout.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2].lstrip("_") == PROFILE_STATE_SYMBOL:
            return int(parts[0], 16)
    return None


def profile_symbol_address(symbols):
    """The address of the title's xodk_profile_state in its main.exe, or a failure saying what is missing."""
    address = find_profile_symbol(symbols)
    if address is None:
        fail(f"{symbols} has no {PROFILE_STATE_SYMBOL}: the title was built with an XODK older than its profiler, or the "
             "symbols are another title's")
    return address


def other_build(symbols):
    """The main.exe of a title's other build: build/debug/bin's for build/bin's and the reverse (XODK_DEBUG=yes builds
    into build/debug). None when symbols is in neither folder."""
    symbols = pathlib.Path(symbols)
    if symbols.parent.name != "bin":
        return None
    if symbols.parent.parent.name == "debug":
        return symbols.parent.parent.parent / "bin" / symbols.name
    return symbols.parent.parent / "debug" / "bin" / symbols.name


class TitleCode:
    """A title's code as its main.exe describes it, for walking the stacks of CPU samples on the PC: the unwind rows of
    .debug_frame (llvm-dwarfdump; titles build with -funwind-tables, and the tables never go into the XBE), the functions
    by address (llvm-nm, names through llvm-cxxfilt) and the .text bytes (to check that a word found on the stack follows
    a call instruction)."""

    ROW = re.compile(r"^\s+0x([0-9a-f]+): CFA=(E[A-Z]{2})\+(\d+): (.*)$")
    SAVED = re.compile(r"(E[A-Z]{2})=\[CFA-(\d+)\]")
    FDE = re.compile(r"FDE cie=\w+ pc=([0-9a-f]+)\.\.\.([0-9a-f]+)")

    def __init__(self, symbols):
        clang = find_llvm_21()
        if clang is None:
            fail("LLVM 21 is needed to read the title's symbols (`xodk doctor` says how)")
        tools = clang.parent
        self.symbols, self.tools, self.located = pathlib.Path(symbols), tools, {}
        # The title's folder: the one its build/ folder is in (main.exe is in build/bin/ or build/debug/bin/).
        resolved = self.symbols.resolve()
        self.title_folder = next((folder.parent for folder in resolved.parents if folder.name == "build"), resolved.parent)

        def run(*command, stdin=None):
            try:
                return subprocess.run([str(tools / command[0]), *command[1:]], input=stdin, capture_output=True, text=True, timeout=120).stdout
            except (OSError, subprocess.TimeoutExpired) as error:
                fail(f"{command[0]} could not read {symbols}: {error}")

        # The unwind rows, each with where its function ends.
        self.rows, end = [], 0
        for line in run("llvm-dwarfdump", "--debug-frame", str(symbols)).splitlines():
            fde = self.FDE.search(line)
            if fde:
                end = int(fde.group(2), 16) if int(fde.group(1), 16) != 0 else 0
                continue
            row = self.ROW.match(line)
            if row and end:
                saved = {register: int(offset) for register, offset in self.SAVED.findall(row.group(4))}
                self.rows.append((int(row.group(1), 16), end, row.group(2), int(row.group(3)), saved))
        self.rows.sort(key=lambda row: row[0])
        self.row_starts = [row[0] for row in self.rows]
        # The functions by address.
        listed = []
        for line in run("llvm-nm", "-n", "--defined-only", str(symbols)).splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] in "tT":
                listed.append((int(parts[0], 16), parts[2]))
        demangled = run("llvm-cxxfilt", "-_", "--no-params", stdin="\n".join(name for _, name in listed)).splitlines()
        self.function_starts = [address for address, _ in listed]
        self.function_names = [re.sub(r"@\d+$", "", text if text else name.lstrip("_")) for (_, name), text in
                               zip(listed, demangled + [""] * (len(listed) - len(demangled)))]
        # The functions a thread starts in (the runtime's StartThread, which the kernel calls): a walk that reaches one has
        # the whole stack; its return address is the kernel's, which samples need not hold.
        self.outermost = {address for address, name in zip(self.function_starts, self.function_names)
                          if name == "StartThread" or name.endswith("::StartThread")}
        # The code's bytes, from the PE file's section table (Microsoft's PE format: the COFF header at e_lfanew + 4, the
        # image base at offset 28 of the 32-bit optional header, then 40-byte section headers).
        self.text_start, self.text = 0, b""
        image = pathlib.Path(symbols).read_bytes()
        header = struct.unpack_from("<I", image, 0x3C)[0] + 4
        sections, optional_bytes = struct.unpack_from("<2xH12xH", image, header)
        image_base = struct.unpack_from("<I", image, header + 20 + 28)[0]
        for index in range(sections):
            entry = header + 20 + optional_bytes + 40 * index
            name, virtual_size, virtual_address, raw_size, raw_offset = struct.unpack_from("<8sIIII", image, entry)
            if name.rstrip(b"\0") == b".text":
                self.text_start = image_base + virtual_address
                self.text = image[raw_offset:raw_offset + min(raw_size, virtual_size)]

    def in_code(self, address):
        return self.text_start <= address < self.text_start + len(self.text)

    # Code that is the C and C++ libraries, the runtime or the profiler: never where a cost "comes from".
    LIBRARY_PATHS = ("/include/stdlib/", "third_party/picolibc/", "/src/runtime/", "/src/profile/", "/include/xodk/profile/", "/runtime/c/",
                     "libcxx/", "libcxxabi/", "libunwind/", "stdlib_new_delete")
    # The kinds of code a frame is in (CodeFrames): the title's own, the SDK's and other libraries', the C and C++ libraries'.
    OWN, OTHER, LIBRARY = 2, 1, 0

    def locate(self, addresses):
        """Looks addresses up in main.exe's line tables (llvm-symbolizer, inlined functions included), for describe."""
        wanted = sorted({address for address in addresses if address not in self.located})
        if not wanted:
            return
        try:
            output = subprocess.run([str(self.tools / "llvm-symbolizer"), f"--obj={self.symbols}", "--inlining", "--output-style=JSON", "--no-demangle"],
                                    input="\n".join(f"0x{address:x}" for address in wanted), capture_output=True, text=True, timeout=300).stdout
        except (OSError, subprocess.TimeoutExpired) as error:
            fail(f"llvm-symbolizer could not read {self.symbols}: {error}")
        answers = {}
        for line in output.splitlines():
            try:
                entry = json.loads(line)
                answers[int(entry["Address"], 16)] = entry.get("Symbol") or []
            except (ValueError, KeyError, TypeError):
                continue
        # Names as the line tables or the symbol table give them: C++ ones mangled (with the PE ABI's extra underscore when
        # they come from the symbol table), C ones with its one underscore.
        def unprefixed(raw):
            return raw[1:] if raw.startswith("__Z") else raw

        mangled = sorted({unprefixed(frame.get("FunctionName", "")) for frames in answers.values() for frame in frames} - {"", "??"})
        try:
            plain = subprocess.run([str(self.tools / "llvm-cxxfilt"), "--no-params"], input="\n".join(mangled), capture_output=True, text=True,
                                   timeout=120).stdout.splitlines()
        except (OSError, subprocess.TimeoutExpired):
            plain = []
        names = {}
        for raw, text in zip(mangled, plain + [""] * (len(mangled) - len(plain))):
            # C names carry the PE ABI's leading underscore, and stdcall ones an @ and their arguments' bytes.
            name = text if raw.startswith("_Z") and text else (raw[1:] if raw.startswith("_") else raw)
            names[raw] = profile_short_name(re.sub(r"@\d+$", "", name))
        for address in wanted:
            described = []
            frames = answers.get(address, [])
            for position, frame in enumerate(frames):
                path, line = frame.get("FileName", ""), frame.get("Line", 0)
                # The C++ library's inlined helpers (std::sin, a vector's growth) are left out: the line that used them is
                # in the function around them.
                if "/include/stdlib/c++/" in path and position < len(frames) - 1:
                    continue
                function = names.get(unprefixed(frame.get("FunctionName", "")), "") or self.function_of(address)
                described.append((function,) + self.place(path, line))
            self.located[address] = described or [(self.function_of(address), "", self.OTHER)]

    def place(self, path, line):
        """A source line as the report names it, and its kind: the title's own files from the title's folder, others by name."""
        if not path or path == "??":
            return "", self.OTHER
        resolved = pathlib.Path(path)
        own = False
        if resolved.is_absolute():
            try:
                relative = resolved.relative_to(self.title_folder)
                own = relative.parts[:1] != ("build",)
            except ValueError:
                pass
        if any(part in path for part in self.LIBRARY_PATHS):
            kind = self.LIBRARY
        else:
            kind = self.OWN if own else self.OTHER
        shown = str(relative) if own else resolved.name
        return (f"{shown}:{line}" if line else shown), kind

    def describe(self, address, returns):
        """The functions at a code address, innermost first, each (function, "file:line", kind); returns: the address is a
        return address (its call is the line before it). Call locate first for many addresses."""
        key = address - 1 if returns else address
        if key not in self.located:
            self.locate([key])
        return self.located[key]


    def function_of(self, address):
        index = bisect.bisect_right(self.function_starts, address) - 1
        return self.function_names[index] if index >= 0 else f"0x{address:08x}"

    def row_of(self, address):
        index = bisect.bisect_right(self.row_starts, address) - 1
        if index < 0 or address >= self.rows[index][1]:
            return None
        return self.rows[index]

    def follows_call(self, address):
        """Whether address is just after a call instruction: call rel32 (E8), or call through a register or memory (FF /2
        in its 2 to 7 byte forms)."""
        offset = address - self.text_start
        if offset < 7 or offset > len(self.text):
            return False
        code = self.text
        if code[offset - 5] == 0xE8:
            return True
        for length in (2, 3, 4, 6, 7):
            if code[offset - length] == 0xFF and (code[offset - length + 1] >> 3) & 7 == 2:
                return True
        return False

    # walk's last frame when the stack went on past the words the sample holds.
    DEEPER = -1

    def walk(self, eip, esp, ebp, words, from_title, stops=None):
        """The stack of a sample, innermost first: addresses in the title's code, None for a stretch in the kernel (or code
        without unwind rows) that was skipped by finding the next return address into the title on the stack, and DEEPER
        last when the next frame's return address lies past the stack words the sample holds. words are the stack words
        from esp up: a list, or a map from a word's index (from esp) to its value when the sample holds only some. stops,
        when given, takes a record of why a walk ended at DEEPER (xodk profile capture --walk-report)."""
        dense = len(words) if isinstance(words, list) else None
        if isinstance(words, list):
            words = dict(enumerate(words))
        ebp_from = "sample"
        indexes = sorted(words)
        frames, base, lookup = [], esp, eip
        if from_title and self.in_code(eip):
            frames.append(eip)
        else:
            frames.append(None)
            eip = None
        for _ in range(64):
            if eip is None:
                # The first word past esp that returns into the title's code after a call.
                start = max(0, (esp - base) // 4)
                found = next((index for index in indexes[bisect.bisect_left(indexes, start):]
                              if self.in_code(words[index]) and self.follows_call(words[index])), None)
                if found is None:
                    break
                eip, esp, lookup = words[found], base + 4 * (found + 1), words[found] - 1
                frames.append(eip)
                continue
            row = self.row_of(lookup)
            if row is None:
                eip = None
                continue
            _, _, register, offset, saved = row
            frame_base = (esp if register == "ESP" else ebp) + offset
            slot = (frame_base - 4 - base) // 4
            starts = bisect.bisect_right(self.function_starts, lookup) - 1
            if starts >= 0 and self.function_starts[starts] in getattr(self, "outermost", ()):
                break
            if slot not in words:
                frames.append(self.DEEPER)
                if stops is not None:
                    stops.append({"function": f"{lookup + 1:08x}", "rule": f"CFA={register}{offset:+d}, return address at CFA-4",
                                  "ebp": f"{ebp:08x}", "ebpFrom": ebp_from, "frameBase": f"{frame_base:08x}",
                                  "slotOffset": frame_base - 4 - base, "frames": len(frames) - 1,
                                  "slotIn": "below esp" if slot < 0 else "dense words" if dense is not None and slot < dense
                                  else "past the held words"})
                break
            if "EBP" in saved and (frame_base - saved["EBP"] - base) // 4 in words:
                ebp = words[(frame_base - saved["EBP"] - base) // 4]
                ebp_from = f"saved at CFA-{saved['EBP']}"
            elif "EBP" in saved:
                ebp_from = f"saved at CFA-{saved['EBP']}, slot not held"
            eip, esp = words[slot], frame_base
            if not self.in_code(eip):
                break
            frames.append(eip)
            lookup = eip - 1
        return frames


class KernelSymbols:
    """An oxoskrnl.elf's function symbols by address for resolving kernel samples (Where == 1): names from its symbol
    table, C++ names demangled with LLVM's MSVC undecorator (llvm-undname). The file's kernel version, from the static
    array SetKernelVersionText copies, is checked against the console's kernel= before its names are used."""

    CONVENTIONS = ("__cdecl", "__stdcall", "__fastcall", "__thiscall", "__vectorcall")

    def __init__(self, symbols):
        clang = find_llvm_21()
        if clang is None:
            fail("LLVM 21 is needed to read the kernel's symbols (`xodk doctor` says how)")
        self.path, self.tools = pathlib.Path(symbols), clang.parent
        try:
            listing = subprocess.run([str(self.tools / "llvm-nm"), "-n", "--defined-only", str(self.path)], capture_output=True, text=True,
                                     timeout=60).stdout
        except (OSError, subprocess.TimeoutExpired) as error:
            fail(f"llvm-nm could not read {symbols}: {error}")
        version_address = None
        by_address = {}
        for line in listing.splitlines():
            parts = line.split()
            if len(parts) != 3:
                continue
            address = int(parts[0], 16) if re.fullmatch(r"[0-9a-fA-F]+", parts[0]) else None
            if address is None:
                continue
            if parts[1] in "tTwW":
                by_address.setdefault(address, []).append(parts[2])
            if "SetKernelVersionText" in parts[2] and "number@" in parts[2]:
                version_address = address
        if not by_address:
            fail(f"{symbols} has no function symbols")
        mangled = sorted({name for names in by_address.values() for name in names if name.startswith("?")})
        demangled = {}
        if mangled:
            try:
                output = subprocess.run([str(self.tools / "llvm-undname")], input="\n".join(mangled) + "\n", capture_output=True, text=True,
                                        timeout=120).stdout.splitlines()
            except (OSError, subprocess.TimeoutExpired):
                output = []
            position = 0
            while position < len(output):
                raw = output[position].strip()
                position += 1
                if not raw:
                    continue
                text = output[position].strip() if position < len(output) else ""
                position += 1
                demangled[raw] = self.short_name(text) if text and not text.startswith("error") else None
        picked = {}
        for address, names in by_address.items():
            plain = next((name for name in names if not name.startswith(("?", "_", "@"))), None)
            msvc = next((demangled.get(name) for name in names if name.startswith("?") and demangled.get(name)), None)
            if plain is not None:
                picked[address] = plain
            elif msvc is not None:
                picked[address] = msvc
            else:
                name = names[0]
                picked[address] = re.sub(r"@\d+$", "", name[1:]) if name.startswith(("_", "@")) else name
        ordered = sorted(picked.items())
        self.starts = [address for address, _ in ordered]
        self.names = [name for _, name in ordered]
        self.version = self.read_version(version_address)

    @classmethod
    def short_name(cls, demangled):
        """A demangled MSVC function name without its return type, calling convention and parameters."""
        rest = demangled
        for convention in cls.CONVENTIONS:
            marker = f" {convention} "
            if marker in rest:
                rest = rest.split(marker, 1)[1]
                break
        depth = 0
        for position, character in enumerate(rest):
            if character == "<":
                depth += 1
            elif character == ">" and depth > 0:
                depth -= 1
            elif character == "(" and depth == 0:
                return rest[:position].strip()
        return rest.strip()

    def read_version(self, version_address):
        """The kernel's version string ("0.6.10", "DEV") from the array at version_address in the ELF, or None."""
        if version_address is None:
            return None
        try:
            image = self.path.read_bytes()
            section_offset = struct.unpack_from("<I", image, 0x20)[0]
            section_size, section_count = struct.unpack_from("<HH", image, 0x2E)
        except (OSError, struct.error):
            return None
        if section_offset == 0 or section_size < 40:
            return None
        for index in range(section_count):
            entry = section_offset + index * section_size
            try:
                address, offset, size = struct.unpack_from("<III", image, entry + 12)
            except struct.error:
                return None
            if address <= version_address < address + size:
                start = offset + version_address - address
                raw = image[start:start + 24].split(b"\0", 1)[0]
                try:
                    text = raw.decode("ascii")
                except UnicodeDecodeError:
                    return None
                return text if text and all(33 <= ord(character) < 127 for character in text) else None
        return None

    def lookup(self, address):
        """The function name containing address, or None."""
        index = bisect.bisect_right(self.starts, address) - 1
        return self.names[index] if index >= 0 else None

    def matches(self, kernel_status):
        """Whether the ELF's version agrees with the console's kernel= status ("0.6.10+s" matches "0.6.10"; the suffix
        says how the build runs, not which build it is). Unknown versions do not disagree."""
        if self.version is None or not kernel_status:
            return True
        expected = kernel_status.split("/", 1)[0]
        if expected.startswith("v"):
            expected = expected[1:]
        return expected.split("+", 1)[0] == self.version


class CodeFrames:
    """The functions of a capture's stacks, each once: [function name, "file:line", kind] (TitleCode.OWN...), for the
    capture file's codeFrames (the names as indexes into its names)."""

    def __init__(self):
        self.frames, self.indexes = [], {}

    def add(self, function, location="", kind=TitleCode.LIBRARY):
        key = (function, location, kind)
        if key not in self.indexes:
            self.indexes[key] = len(self.frames)
            self.frames.append(key)
        return self.indexes[key]

    def of_stack(self, code, frames):
        """Frame indexes for a walked stack of return addresses (TitleCode.walk), innermost first."""
        indexes = []
        for frame in frames:
            if frame == TitleCode.DEEPER:
                indexes.append(self.add("(deeper than the copy)"))
            elif frame is None:
                if not indexes or self.frames[indexes[-1]][0] != "(kernel)":
                    indexes.append(self.add("(kernel)"))
            else:
                indexes.extend(self.add(*described) for described in code.describe(frame, True))
        return indexes


SAMPLE_HEADER = re.compile(rb"OXOS-SAMPLES from=(\d+) next=(\d+) dropped=(\d+) size=(\d+)(?: scan=(\d+))?(?: pmc=(\d+))?(?: gpu=(\d+))?\n")
SAMPLE = struct.Struct("<QIIIIBBBB")  # time stamp, eip, esp, ebp, thread, where, IRQL, stack words read, flags
# With a scan (scan=N), after the stack words: the entries kept and those left out (u16 each), then each entry's offset
# from esp in words (u16) and the word (u32): the words found up the stack that are return addresses or stack addresses.
SAMPLE_SCAN_COUNTS = struct.Struct("<HH")
SAMPLE_SCAN_ENTRY = struct.Struct("<HI")
SAMPLE_WHERE_TITLE = 0
# A sample's context from Where and IRQL (passive 0, APC 1, dispatch 2; profile 26 and clock 28 are above dispatch).
PROFILE_SAMPLE_LEVELS = ("title passive", "title dispatch or above", "kernel passive or APC", "kernel dispatch",
                         "kernel above dispatch", "OXOS extension")
PROFILE_LEVEL_FRAMES = {0: "(title)", 1: "(title, dispatch or above)", 2: "(kernel, passive or APC)", 3: "(kernel, dispatch)",
                        4: "(kernel, above dispatch)", 5: "(OXOS extension)"}


def profile_sample_level(where, irql):
    """The sample's context: 0 title passive, 1 title dispatch or above, 2 kernel passive or APC, 3 kernel dispatch,
    4 kernel above dispatch, 5 OXOS extension."""
    if where == 0:
        return 0 if irql < 2 else 1
    if where == 3:
        return 5
    if irql < 2:
        return 2
    if irql == 2:
        return 3
    return 4


class CpuSampler:
    """OXOS's CPU sampler (oxos_gdb 1.2.3 on; OXOS-SAMPLE and OXOS-SAMPLES? on UDP 2161, nothing stopped): started at HZ
    with WORDS stack words a sample, read on a thread of its own while a capture runs, stopped and read to its end."""

    def __init__(self, address, port, hz, words, scan=0, code_range=None, depth=0, keep_seconds=0.0, pmc=False, mode="title",
                 auto_depth=False, gpu=False):
        self.address, self.port, self.hz, self.words = address, port, hz, words
        # title: samples only threads in the title's code (OXOS skips idle); all: every tick, idle included (--sample-idle).
        self.mode = mode
        # Automatic sample depth: watch the first second's scan-cut flags and raise depth= when over 5% are cut.
        self.auto_depth = auto_depth
        self.auto_checked = False
        self.depth_pending = None
        # How far up the stack the scan reads, in KB (oxos_gdb's depth=, 16 to 64; 0: the debugger's default).
        self.depth = depth
        self.start_line = None
        # Count the hardware counters (oxos_gdb 1.2.3 on; OXOS-PMC must be on): records carry two delta words after the
        # 28-byte header.
        self.pmc = pmc
        self.pmc_header = False
        # GPU get/put fields on every sample (OXOS-FEATURES gpusample=1): 8 bytes after the counters.
        self.gpu = gpu
        self.gpu_header = False
        # While waiting for a trigger a long time, only the last keep_seconds of samples are kept (0: all of them).
        self.keep_seconds = keep_seconds
        self.tsc_khz = 733333
        # The scan of the rest of the stack (oxos_gdb's scan=N code=START-END): up to N words that return into the
        # title's code (code_range) or point into the stack, so a walk reaches the stack's top past WORDS.
        self.scan, self.code_range = scan, code_range
        self.socket = udp_socket()
        self.socket.settimeout(0.3)
        self.samples, self.dropped, self.position = [], 0, None
        self.stop_line = None
        self.stopping = threading.Event()
        self.thread = None

    def command(self, text):
        """One OXOS-SAMPLE command; its answer line, or None after a few tries."""
        for _ in range(6):
            self.socket.sendto(f"OXOS-SAMPLE {text}".encode(), (self.address, self.port))
            deadline = time.monotonic() + 0.5
            while time.monotonic() < deadline:
                try:
                    answer, _ = self.socket.recvfrom(4096)
                except socket.timeout:
                    break
                if answer.startswith(b"OXOS-SAMPLE "):
                    return answer.decode(errors="replace").strip()
        return None

    def ask(self):
        """One `OXOS-SAMPLES? N`; the samples it brought are kept. False without an answer."""
        question = b"OXOS-SAMPLES?" + (f" {self.position}".encode() if self.position is not None else b"")
        self.socket.sendto(question, (self.address, self.port))
        deadline = time.monotonic() + 0.3
        while time.monotonic() < deadline:
            try:
                answer, _ = self.socket.recvfrom(4096)
            except socket.timeout:
                return False
            match = SAMPLE_HEADER.match(answer)
            if not match:
                continue
            first, following, dropped, size = (int(value) for value in match.groups()[:4])
            if self.position is not None and first < self.position:
                continue  # a late answer to an earlier question
            self.pmc_header = match.group(6) == b"1" or self.pmc_header
            self.gpu_header = match.group(7) == b"1" or self.gpu_header
            self.dropped = dropped
            body = answer[match.end():]
            offset = 0
            while size and offset + size <= len(body):
                # With a scan a sample is its fixed part, then 6 bytes for each entry kept.
                kept = SAMPLE_SCAN_COUNTS.unpack_from(body, offset + size - SAMPLE_SCAN_COUNTS.size)[0] if match.group(5) else 0
                length = size + kept * SAMPLE_SCAN_ENTRY.size
                if offset + length > len(body):
                    break
                self.samples.append(body[offset:offset + length])
                offset += length
            self.position = following
            self.trim()
            return True
        return False

    def deeper_depth_needed(self):
        """After the first second of samples: the deeper scan depth to restart with when more than 5% of the samples had
        the scan cut (flag bit 0), or None. Marks the check done."""
        if not self.auto_depth or self.scan == 0 or self.auto_checked or len(self.samples) < 2:
            return None
        first = SAMPLE.unpack_from(self.samples[0])[0]
        newest = SAMPLE.unpack_from(self.samples[-1])[0]
        if newest - first < self.tsc_khz * 1000:
            return None
        self.auto_checked = True
        total = cut = 0
        for raw in self.samples:
            stamp, _eip, _esp, _ebp, _thread, _where, _irql, _words, flags = SAMPLE.unpack_from(raw)
            if stamp <= first + self.tsc_khz * 1000:
                total += 1
                if flags & 0x01:
                    cut += 1
        if total >= 20 and cut * 20 > total:
            current = self.depth if self.depth else 16
            if current < 64:
                self.depth_pending = min(64, max(32, current * 2))
                return self.depth_pending
        return None

    def apply_depth(self, depth):
        """Stops the sampler, raises its scan depth to depth KB and starts it again (the first second's samples are
        dropped so that the capture has one sampler's records)."""
        self.stopping.set()
        if self.thread:
            self.thread.join(timeout=5)
        self.command("stop")
        self.depth = depth
        self.depth_pending = None
        self.auto_checked = True
        self.samples, self.dropped, self.position = [], 0, None
        self.pmc_header = False
        self.gpu_header = False
        self.stopping.clear()
        line = self.start()
        self.start_line = line
        return line

    def trim(self):
        """Drops samples older than the last keep_seconds, read from the newest sample's time stamp and the clock's rate."""
        if not self.keep_seconds or not self.samples:
            return
        newest = struct.unpack_from("<Q", self.samples[-1])[0]
        cutoff = newest - int(self.keep_seconds * self.tsc_khz * 1000)
        keep = 0
        while keep < len(self.samples) and struct.unpack_from("<Q", self.samples[keep])[0] < cutoff:
            keep += 1
        if keep:
            del self.samples[:keep]

    def start(self):
        line = None
        pmc = " pmc" if self.pmc else ""
        gpu = " gpu" if self.gpu else ""
        if self.scan and self.code_range:
            depth = f" depth={self.depth}" if self.depth else ""
            line = self.command(f"start {self.hz} {self.words} {self.mode} scan={self.scan} code={self.code_range[0]:x}-{self.code_range[1]:x}{depth}{pmc}{gpu}")
            if line is not None and "error" in line and not self.pmc:
                # A debugger from before the scan (oxos_gdb 1.2.3's first builds): the stack words alone, more of them.
                self.scan, self.words = 0, 64
                line = None
        if line is not None and "error" in line and self.gpu:
            # A debugger without the gpu option: sample without the GPU fields.
            self.gpu = False
            gpu = ""
            line = None
        if line is None:
            line = self.command(f"start {self.hz} {self.words} {self.mode}{pmc}{gpu}")
        if line is None or not line.split()[1:2] or line.split()[1] not in ("on", "starting"):
            return line
        rate = re.search(r"tsc_khz=(\d+)", line)
        if rate:
            self.tsc_khz = int(rate.group(1))
        started_mode = re.search(r"mode=(\w+)", line)
        if started_mode:
            self.mode = started_mode.group(1)
        self.position = None

        def read():
            while not self.stopping.is_set():
                if not self.ask():
                    time.sleep(0.01)

        self.thread = threading.Thread(target=read, daemon=True)
        self.thread.start()
        return line

    def stop(self):
        """Stops sampling, then reads what is left (with a time limit)."""
        line = self.command("stop")
        self.stop_line = line
        self.stopping.set()
        if self.thread:
            self.thread.join(timeout=5)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            before = len(self.samples)
            if not self.ask() or len(self.samples) == before:
                break
        self.socket.close()
        return line


def write_raw_samples(path, sampler, code):
    """The sampler's start line and each sample's record as it came (flags, stack words read, the scan's kept and left-out
    counts and its entries), each entry classed as title code, a stack address, the kernel's image or another value, with
    its distance from its own stack slot: for checking what fills a sample's scan (xodk profile capture --raw-samples)."""
    text_end = code.text_start + len(code.text)
    records = []
    for record in sampler.samples:
        stamp, eip, esp, ebp, thread, where, irql, read, flags = SAMPLE.unpack_from(record)
        entry = {"thread": thread, "where": where, "eip": f"{eip:08x}", "esp": f"{esp:08x}", "flags": flags, "read": read}
        if sampler.scan:
            entries_at = SAMPLE.size + 4 * sampler.words
            kept, left_out = SAMPLE_SCAN_COUNTS.unpack_from(record, entries_at)
            classes = {"code": 0, "kernel": 0, "stack": 0, "other": 0}
            listed = []
            for index in range(kept):
                offset, value = SAMPLE_SCAN_ENTRY.unpack_from(record, entries_at + SAMPLE_SCAN_COUNTS.size + index * SAMPLE_SCAN_ENTRY.size)
                # A stack address: from esp up to the scan's 16 KB reach. Its distance from its own slot (esp + 4 x offset)
                # tells a saved frame pointer (pointing up) from a pointer to a local below it.
                slot = esp + 4 * offset
                if code.text_start <= value < text_end:
                    kind = "code"
                elif esp <= value < esp + 0x4000:
                    kind = "stack"
                elif value >= 0x80010000:
                    kind = "kernel"
                else:
                    kind = "other"
                classes[kind] += 1
                listed.append([offset, f"{value:08x}", kind, value - slot])
            entry.update({"kept": kept, "leftOut": left_out, "classes": classes, "entries": listed})
        records.append(entry)
    pathlib.Path(path).write_text(json.dumps({"start": sampler.start_line, "words": sampler.words, "scan": sampler.scan,
                                              "code": [f"{code.text_start:08x}", f"{text_end:08x}"], "samples": records}) + "\n")


def profile_sample_gpu_fields(samples, pmc=False):
    """Each sample's GPU fields from contract CN2: [GpuGet, GpuPut, busy] when its flags carry GPU_FIELDS (0x10), else
    None; the fields follow the 28-byte header and, with pmc, the 8 counter bytes."""
    values = []
    for record in samples:
        fields = SAMPLE.unpack_from(record)
        flags = fields[8]
        if not (flags & 0x10):
            values.append(None)
            continue
        offset = SAMPLE.size + (8 if pmc or (flags & 0x04) else 0)
        gpu_get, gpu_put = struct.unpack_from("<II", record, offset)
        values.append([gpu_get, gpu_put, 1 if (flags & 0x20) else 0])
    return values


def profile_cpu_stacks(samples, code, words, frame_table, scanned=False, stops=None, kernel_symbols=None, pmc=False, gpu=False):
    """The samples' stacks walked with the title's unwind rows and looked up in its line tables: (stacks as lists of
    frame_table indexes innermost first, inlined functions included, samples as [time stamp, thread, stack index],
    levels as the context index of each sample in PROFILE_SAMPLE_LEVELS, and with pmc the counter deltas [c0, c1] of
    each sample). scanned: the samples carry a scan of the stack after their words. kernel_symbols (KernelSymbols):
    resolves a kernel sample's instruction pointer to its function name, placed inside the sample's kernel level frame
    so it appears as its child in the call tree."""
    walked = []
    levels = []
    deltas = []
    for record in samples:
        stamp, eip, esp, ebp, thread, where, irql, read, flags = SAMPLE.unpack_from(record)
        level = profile_sample_level(where, irql)
        levels.append(level)
        kernel_leaf = kernel_symbols.lookup(eip) if kernel_symbols is not None and level in (2, 3, 4) else None
        counters_present = pmc or bool(flags & 0x04)
        gpu_present = gpu or bool(flags & 0x10)
        if counters_present:
            deltas.append(list(struct.unpack_from("<II", record, SAMPLE.size)))
        stack_offset = SAMPLE.size + (8 if counters_present else 0) + (8 if gpu_present else 0)
        stack_words = dict(enumerate(struct.unpack_from(f"<{words}I", record, stack_offset)[:read])) if words else {}
        if scanned:
            entries_at = stack_offset + 4 * words
            count = SAMPLE_SCAN_COUNTS.unpack_from(record, entries_at)[0]
            for entry in range(count):
                offset, value = SAMPLE_SCAN_ENTRY.unpack_from(record, entries_at + SAMPLE_SCAN_COUNTS.size + entry * SAMPLE_SCAN_ENTRY.size)
                stack_words[offset] = value
        walked.append((stamp, thread, level, kernel_leaf, code.walk(eip, esp, ebp, stack_words, where == SAMPLE_WHERE_TITLE, stops)))
        if stops and "thread" not in stops[-1]:
            stops[-1].update({"thread": thread, "esp": f"{esp:08x}", "denseWords": read, "scanEntries": len(stack_words) - read})
    # Every address looked up at once: the first frame is where the processor was, the others return addresses.
    code.locate({(frame - 1 if position else frame) for _, _, _, _, frames in walked for position, frame in enumerate(frames)
                 if frame is not None and frame != TitleCode.DEEPER})
    stacks, indexes, kept = [], {}, []
    for stamp, thread, level, kernel_leaf, frames in walked:
        stack = []
        for position, frame in enumerate(frames):
            if frame == TitleCode.DEEPER:
                stack.append(frame_table.add("(deeper than the sample)"))
            elif frame is None:
                if position == 0 and kernel_leaf is not None:
                    stack.append(frame_table.add(kernel_leaf, "", TitleCode.OTHER))
                name = PROFILE_LEVEL_FRAMES.get(level, "(kernel)")
                if not stack or frame_table.frames[stack[-1]][0] != name:
                    stack.append(frame_table.add(name))
            else:
                stack.extend(frame_table.add(*described) for described in code.describe(frame, position > 0))
        key = tuple(stack)
        if key not in indexes:
            indexes[key] = len(stacks)
            stacks.append(stack)
        kept.append([stamp, thread, indexes[key]])
    return stacks, kept, levels, deltas


def stopped_reader(debugger):
    """A read(address, length) of the stopped title through gdb's memory reads."""
    return lambda address, length: debugger.read_memory(address, length, length)


def read_profile_state(read, address):
    """The recorder's state block: the base fields, then each version's appended fields up to the title's version (older
    titles' blocks are shorter, so only their own versions' bytes are read). read(address, length) reads title memory
    through the stopped debugger or the running title's memory service."""
    data = read(address, PROFILE_STATE.size)
    if len(data) < PROFILE_STATE.size:
        raise ConnectionError(f"could not read the profiler state at 0x{address:08x} ({len(data)} bytes)")
    values = PROFILE_STATE.unpack_from(data)
    keys = ("magic", "version", "eventBytes", "capacity", "ring", "recording", "request", "requestedRingBytes", "written", "frames",
            "cyclesPerSecond", "options", "requestedOptions")
    state = dict(zip(keys, values))
    if state["magic"] != PROFILE_STATE_MAGIC:
        raise ConnectionError(f"no profiler state at 0x{address:08x} (the symbols are not the running title's)")
    extra = ((PROFILE_PICTURES.size if state["version"] >= 2 else 0) + (PROFILE_STACKS.size if state["version"] >= 3 else 0)
             + (PROFILE_THREADS.size if state["version"] >= 4 else 0) + (PROFILE_LOG.size if state["version"] >= 5 else 0)
             + (PROFILE_TRIGGER.size if state["version"] >= 6 else 0) + (PROFILE_FRAME_RING.size if state["version"] >= 7 else 0)
             + (PROFILE_DRAW_INTERVAL.size if state["version"] >= 8 else 0) + (PROFILE_PHASE6.size if state["version"] >= 9 else 0)
             + (PROFILE_FRAME_CHOICE.size if state["version"] >= 10 else 0) + (PROFILE_WHAT_IF.size if state["version"] >= 11 else 0)
             + (PROFILE_PUSH_BUFFER.size if state["version"] >= 12 else 0))
    data = read(address + PROFILE_STATE.size, extra) if extra else b""
    if len(data) < extra:
        raise ConnectionError(f"could not read the profiler state at 0x{address:08x} ({len(data)} of {extra} extra bytes)")
    offset = 0
    pictures = (0, 0, 0, 0)
    if state["version"] >= 2:
        pictures = PROFILE_PICTURES.unpack_from(data, offset)
        offset += PROFILE_PICTURES.size
    state.update(zip(("pictures", "pictureUsed", "pictureCount", "pictureBytes"), pictures))
    stacks = (0,) * 8
    if state["version"] >= 3:
        stacks = PROFILE_STACKS.unpack_from(data, offset)
        offset += PROFILE_STACKS.size
    state.update(zip(("stacks", "stackSlots", "stackWritten", "allocations", "allocationSlots", "allocationsMade", "allocationsUntracked",
                      "allocationBytesMade"), stacks))
    threads = (0, 0)
    if state["version"] >= 4:
        threads = PROFILE_THREADS.unpack_from(data, offset)
        offset += PROFILE_THREADS.size
    state.update(zip(("threadNames", "threadNameSlots"), threads))
    log = (0, 0, 0)
    if state["version"] >= 5:
        log = PROFILE_LOG.unpack_from(data, offset)
        offset += PROFILE_LOG.size
    state.update(zip(("logRing", "logSize", "logWritten"), log))
    trigger = (0, 0, 0, 0)
    if state["version"] >= 6:
        trigger = PROFILE_TRIGGER.unpack_from(data, offset)
        offset += PROFILE_TRIGGER.size
    state.update(zip(("triggered", "triggerFrame", "triggerFrameMs", "triggerAfterFrames"), trigger))
    frame_ring = (0, 0, 0)
    if state["version"] >= 7:
        frame_ring = PROFILE_FRAME_RING.unpack_from(data, offset)
        offset += PROFILE_FRAME_RING.size
    state.update(zip(("frameSummaries", "frameSummarySlots", "frameSummaryWritten"), frame_ring))
    draw_interval = (1, 1)
    if state["version"] >= 8:
        draw_interval = PROFILE_DRAW_INTERVAL.unpack_from(data, offset)
        offset += PROFILE_DRAW_INTERVAL.size
    state.update(zip(("drawFrameInterval", "requestedDrawFrameInterval"), draw_interval))
    phase6 = (0, 0, 0, 0, 0)
    if state["version"] >= 9:
        phase6 = PROFILE_PHASE6.unpack_from(data, offset)
        offset += PROFILE_PHASE6.size
    state.update(zip(("allocationSites", "allocationSiteSlots", "memorySnapshots", "memorySnapshotSlots", "memorySnapshotWritten"), phase6))
    frame_choice = (8191, 0, 0, 0, 0, 0)
    if state["version"] >= 10:
        frame_choice = PROFILE_FRAME_CHOICE.unpack_from(data, offset)
        offset += PROFILE_FRAME_CHOICE.size
    state.update(zip(("frameCaptureDraws", "requestedFrameCaptureDraws", "frameCaptureSkip", "requestedFrameCaptureSkip",
                      "captureFrameTrigger", "requestedCaptureFrameTrigger"), frame_choice))
    what_if = (0, 0, 0)
    if state["version"] >= 11:
        what_if = PROFILE_WHAT_IF.unpack_from(data, offset)
        offset += PROFILE_WHAT_IF.size
    state.update(zip(("whatIf", "whatIfSite", "whatIfActive"), what_if))
    push_buffer = (0, 0)
    if state["version"] >= 12:
        push_buffer = PROFILE_PUSH_BUFFER.unpack_from(data, offset)
        offset += PROFILE_PUSH_BUFFER.size
    state.update(zip(("pushBufferBase", "pushBufferSize"), push_buffer))
    return state


def write_memory(debugger, address, data):
    """gdb's `M` packet: writes data at address in the stopped target."""
    answer = debugger.send_and_reply(f"M{address:x},{len(data):x}:".encode() + data.hex().encode())
    if answer != b"OK":
        raise ConnectionError(f"the debugger did not write 0x{address:08x} ({answer.decode(errors='replace')})")


def profile_session(host, port, work, raise_errors=False):
    """Stops the title, runs work(debugger), lets the title go on; ConnectionError and OSError fail with what happened
    (raise_errors: a ConnectionError is raised for the caller to try again). The debugger is detached on every path."""
    try:
        debugger = RemoteDebugger(host, port)
    except OSError as error:
        fail(f"{debugger_name(host, port)} does not answer ({error})")
    try:
        debugger.stop()
        return work(debugger)
    except ConnectionError:
        if raise_errors:
            raise
        fail(f"{debugger_name(host, port)}: {sys.exc_info()[1] or 'timed out'}")
    except OSError as error:
        fail(f"{debugger_name(host, port)}: {error or 'timed out'}")
    finally:
        if not debugger.detached:
            try:
                debugger.detach()
            except (OSError, ConnectionError):
                pass
        debugger.close()


def profile_request(host, port, features, mem, address, word, values=()):
    """Writes the request fields (offset, value pairs) then the request word into the recorder's state block: through
    OXOS-MEMW when the debugger has mem=2 (nothing stops), else through gdb (the console stops for the write)."""
    if mem is not None and features.supports("mem", 2):
        for offset, value in values:
            mem.write(address + offset, value)
        mem.write(address + PROFILE_REQUEST_OFFSET, word)
        return

    def write(debugger):
        for offset, value in values:
            write_memory(debugger, address + offset, struct.pack("<I", value))
        write_memory(debugger, address + PROFILE_REQUEST_OFFSET, struct.pack("<I", word))

    profile_session(host, port, write)


# The event ring sizes a draws capture tries in turn when the title has no room for the one before (0: the title's
# default, which reuses the ring it already has).
PROFILE_RING_FALLBACKS = (8 * 1024 * 1024, 4 * 1024 * 1024, 0)
# How long a title may take from clearing a start request to recording.
PROFILE_START_SECONDS = 0.5


def profile_start_recording(host, port, features, mem, address, values=(), ring_bytes=0, shrink=False, wait=3.0):
    """Asks the title to record and waits for its answer (it reads the request word at its next frame). The ring's size
    is always written, so a size an earlier capture asked for is not used again. A title with no room for the ring
    answers but does not record, and its ring still holds the last recording: with shrink, smaller rings are tried
    (PROFILE_RING_FALLBACKS), else the capture fails rather than read old events. Returns the ring size it started with,
    or None when the title did not answer within wait seconds (it ended no frame)."""
    sizes = [ring_bytes] + ([size for size in PROFILE_RING_FALLBACKS if size < ring_bytes] if shrink and ring_bytes else [])
    poll = 0.02 if mem is not None else 0.25
    for size in sizes:
        profile_request(host, port, features, mem, address, 1, list(values) + [(PROFILE_REQUESTED_BYTES_OFFSET, size)])
        deadline = time.monotonic() + wait
        state, answered = None, None
        while time.monotonic() < deadline:
            time.sleep(poll)
            state = profile_read_state(host, port, mem, address)
            if state["recording"]:
                break
            # A title built with an older XODK clears the request word before it starts recording, and the start
            # takes some milliseconds (the ring is cleared, the clock measured): a cleared word without a recording counts
            # as no room for the ring only once it has stayed so for PROFILE_START_SECONDS.
            if state["request"] == 0:
                answered = answered or time.monotonic()
                if time.monotonic() - answered >= PROFILE_START_SECONDS:
                    break
        if state is None or (not state["recording"] and state["request"] != 0):
            return None
        if state["recording"]:
            return size
        megabytes = f"{size / (1024 * 1024):g} MB" if size else "default"
        say(f"the title had no room for a {megabytes} event ring")
    fail("the title could not start recording: it has no free memory for the event ring (its last recording is still "
         "in the ring, so nothing was saved). Free memory in the title, or ask for a smaller ring with --ring-bytes")


def profile_read_state(host, port, mem, address, raise_errors=False):
    """The recorder's state block: through OXOS-MEM? when mem is given (nothing stops), else through gdb. A state that
    cannot be read raises ConnectionError through OXOS-MEM?; through gdb it ends the command unless raise_errors."""
    if mem is not None:
        return read_profile_state(mem.read, address)
    return profile_session(host, port, lambda debugger: read_profile_state(stopped_reader(debugger), address), raise_errors)


def profile_unreadable_title(facts, symbols, error):
    """Why a capture could not read the recorder's state at its start, in words, from the debugger's status: the title
    is held for gdb, or another program runs than the one the symbols are of."""
    name = facts.get("title_name") or facts.get("title") or "no title the debugger names"
    if facts.get("held") == "1":
        return (f"{name} is held for gdb (at its start, or at a bug check), so it has nothing to record: start it with `make run` "
                "(`xodk deploy --no-wait`), which turns the debugger's wait for gdb off, then profile")
    return (f"the profiler state of {symbols} cannot be read from what runs on the console ({name}): start that build (`make run`) and "
            f"profile while it runs ({error})")


def profile_running_build(host, port, mem, symbols):
    """The main.exe of the title that runs and its recorder state's address: symbols, or the title's other build when
    the console runs that one (a release build started while the debug build is the newer file, or the reverse). A
    title that neither build's state can be read from ends the command with the reason."""
    address = profile_symbol_address(symbols)
    try:
        profile_read_state(host, port, mem, address, raise_errors=True)
        return symbols, address
    except ConnectionError as error:
        other = other_build(symbols)
        other_address = find_profile_symbol(other) if other is not None and other.is_file() else None
        if other_address is not None:
            try:
                profile_read_state(host, port, mem, other_address, raise_errors=True)
                say(f"the console runs the build of {other}, not of {symbols}: its symbols are used")
                return other, other_address
            except ConnectionError:
                pass
        try:
            facts = quiet_status(host, port) or {}
        except (OSError, ConnectionError):
            facts = {}
        fail(profile_unreadable_title(facts, symbols, error))


def profile_first_state(host, port, mem, address, symbols):
    """The recorder's state at a capture's start; a title that cannot be read ends the capture with the reason."""
    try:
        return profile_read_state(host, port, mem, address, raise_errors=True)
    except ConnectionError as error:
        try:
            facts = quiet_status(host, port) or {}
        except (OSError, ConnectionError):
            facts = {}
        fail(profile_unreadable_title(facts, symbols, error))


def profile_read_auxiliary(read, state):
    """Reads the recorder's auxiliary data through read(address, length): pictures, stacks ring, allocation records, the
    thread names table and the debug output ring, kept in state as pictureData, stackData, allocationData, threadTable
    and logData."""
    def checked(address, length):
        data = read(address, length)
        if len(data) < length:
            raise ConnectionError(f"could not read {length} bytes at 0x{address:08x} ({len(data)} returned)")
        return data

    pictures = checked(state["pictures"], state["pictureUsed"]) if state["pictures"] and state["pictureUsed"] else b""
    stack_data = b""
    if state["stacks"] and state["stackWritten"]:
        stack_data = checked(state["stacks"], min(state["stackWritten"], state["stackSlots"]) * PROFILE_STACK_SLOT_BYTES)
    allocation_data = b""
    slot_bytes = PROFILE_ALLOCATION_SLOT_BYTES_V9 if state["version"] >= 9 else PROFILE_ALLOCATION_SLOT_BYTES
    if state["allocations"] and state["allocationSlots"]:
        allocation_data = checked(state["allocations"], state["allocationSlots"] * slot_bytes)
    state["pictureData"], state["stackData"], state["allocationData"] = pictures, stack_data, allocation_data
    allocation_site_data = b""
    if state["version"] >= 9 and state.get("allocationSites") and state.get("allocationSiteSlots"):
        allocation_site_data = checked(state["allocationSites"], state["allocationSiteSlots"] * PROFILE_ALLOCATION_SITE_BYTES)
    state["allocationSiteData"] = allocation_site_data
    memory_snapshot_data = b""
    if state["version"] >= 9 and state.get("memorySnapshots") and state.get("memorySnapshotSlots") and state.get("memorySnapshotWritten"):
        count = min(state["memorySnapshotWritten"], state["memorySnapshotSlots"])
        memory_snapshot_data = checked(state["memorySnapshots"], count * PROFILE_MEMORY_SNAPSHOT_BYTES)
    state["memorySnapshotData"] = memory_snapshot_data
    thread_table = [] if state["version"] >= 4 else None
    if thread_table is not None and state["threadNames"] and state["threadNameSlots"]:
        size = 4 + state["threadNameSlots"] * PROFILE_THREAD_NAME.size
        table = checked(state["threadNames"], size)
        count = min(struct.unpack_from("<I", table, 0)[0], state["threadNameSlots"])
        for index in range(count):
            thread, raw = PROFILE_THREAD_NAME.unpack_from(table, 4 + index * PROFILE_THREAD_NAME.size)
            thread_table.append([thread, raw.split(b"\0", 1)[0].decode(errors="replace")])
    state["threadTable"] = thread_table
    log_data = b""
    if state["version"] >= 5 and state["logRing"] and state["logSize"] and state["logWritten"]:
        log_data = checked(state["logRing"], min(state["logWritten"], state["logSize"]))
    state["logData"] = log_data


def profile_mem_events(mem, state, first=None, last=None, names=None):
    """Reads the ring's events from the running title through OXOS-MEM? (contract C2): slices of 43 events (1,376 bytes)
    a query, each event checked against its sequence and check byte; a failed event is read again once and counted
    lost. Reads from first (default: the ring's oldest kept event) up to last (default written); names is filled for
    the events' names. Returns (events, names, lost): the events as decode_profile_ring gives them, the names as
    address -> text, and the events left out."""
    events, names = [], {} if names is None else names
    lost = 0
    capacity, ring, written = state["capacity"], state["ring"], state["written"]
    if capacity == 0 or ring == 0 or written == 0:
        return events, names, lost
    oldest = max(0, written - capacity)
    start = oldest if first is None else max(first, oldest)
    end = written if last is None else min(written, last)
    if end <= start:
        return events, names, lost
    slices = 43
    index = start
    while index < end:
        count = min(slices, end - index)
        slot = index % capacity
        first_part = min(count, capacity - slot)
        data = mem.read(ring + slot * PROFILE_EVENT.size, first_part * PROFILE_EVENT.size)
        if len(data) < first_part * PROFILE_EVENT.size:
            raise ConnectionError(f"could not read {first_part} events at 0x{ring + slot * PROFILE_EVENT.size:08x} ({len(data)} bytes)")
        if first_part < count:
            more = mem.read(ring, (count - first_part) * PROFILE_EVENT.size)
            if len(more) < (count - first_part) * PROFILE_EVENT.size:
                raise ConnectionError(f"could not read the ring's start at 0x{ring:08x} ({len(more)} bytes)")
            data += more
        for offset in range(count):
            event_index = index + offset
            raw = data[offset * PROFILE_EVENT.size:(offset + 1) * PROFILE_EVENT.size]
            fields = PROFILE_EVENT.unpack_from(raw)
            if fields[1] != event_index + 1 or fields[5] != (fields[1] & 0xFF):
                # One re-read of the failed event: it may have been half-written when the slice was read.
                again = mem.read(ring + (event_index % capacity) * PROFILE_EVENT.size, PROFILE_EVENT.size)
                if len(again) == PROFILE_EVENT.size:
                    fields = PROFILE_EVENT.unpack_from(again)
                if fields[1] != event_index + 1 or fields[5] != (fields[1] & 0xFF):
                    lost += 1
                    continue
            time_, sequence, thread, name, kind, check, extra, value = fields
            events.append({"sequence": sequence, "time": time_, "thread": thread, "name": name, "type": kind, "extra": extra, "value": value})
        index += count
    for event in events:
        name = event["name"]
        if (name and name not in names and event["type"] not in PROFILE_DRAW_LINKS and event["type"] not in PROFILE_CODE_NAMES
                and event["type"] not in PROFILE_OBJECT_EVENTS and event["type"] not in PROFILE_RAW_NAME_EVENTS):
            text = mem.read(name, PROFILE_NAME_BYTES)
            names[name] = text.split(b"\0", 1)[0].decode(errors="replace") if text else ""
    return events, names, lost


def profile_frame_summaries(mem, state, first=None):
    """The frame summary ring's records from index first (default: as many of the newest as it holds) up to
    frameSummaryWritten, oldest first: dicts of endTime, frame, eventIndex, frameCycles, waitCycles, gpuNanoseconds,
    draws, freeMemory and flags (bit 0: over budget). Read in slices of up to 21 records (1,344 bytes) a query."""
    slots, written, ring = state["frameSummarySlots"], state["frameSummaryWritten"], state["frameSummaries"]
    if not slots or not ring or not written:
        return []
    start = max(0, written - slots) if first is None else max(first, written - slots, 0)
    if start >= written:
        return []
    records = []
    per_query = MEM_MAX_READ // PROFILE_FRAME_SUMMARY_BYTES
    index = start
    while index < written:
        slot = index % slots
        run = min(written - index, slots - slot, per_query)
        address = ring + slot * PROFILE_FRAME_SUMMARY_BYTES
        data = mem.read(address, run * PROFILE_FRAME_SUMMARY_BYTES)
        if len(data) < run * PROFILE_FRAME_SUMMARY_BYTES:
            raise ConnectionError(f"could not read {run} frame summaries at 0x{address:08x} ({len(data)} bytes)")
        for offset in range(run):
            values = PROFILE_FRAME_SUMMARY.unpack_from(data, offset * PROFILE_FRAME_SUMMARY_BYTES)
            records.append({"endTime": values[0], "frame": values[1], "eventIndex": values[2], "frameCycles": values[3],
                            "waitCycles": values[4], "gpuNanoseconds": values[5], "draws": values[6], "freeMemory": values[7],
                            "flags": values[8]})
        index += run
    return records


def profile_status_facts(host, port):
    """The debugger's status line facts asked over UDP (nothing stops), else `monitor info` through gdb."""
    facts = quiet_status(host, port)
    if facts is None:
        status_text, _ = profile_session(host, port, lambda debugger: debugger.monitor("info"))
        facts = parse_status_line(status_text)
    return facts


STREAM_EVENT_RATE = 12000  # events a second light streaming keeps up with below the 1,000 query/s ceiling
STREAM_GUARD_EVENTS = 4    # events left unread at the tail while the title records (their writes may not be flushed)


def profile_read_capture(host, port, features, mem, address, started, arguments):
    """The capture's end: the recorder's state, events, names, lost event count and the debugger's status facts, read
    through OXOS-MEM? while the title runs when mem is given, else through gdb with the console stopped."""
    window = READ_WINDOW

    def read_ring(debugger):
        state = read_profile_state(stopped_reader(debugger), address)
        if not state["recording"] and state["capacity"] == 0:
            raise ConnectionError("the title has not recorded: it ends no frames through XODK (SDL_GL_SwapWindow, the canvas, "
                                  "SDL's renderer) or xodk::profile::EndFrame")
        size, binary = debugger.features()
        chunk = max(256, size - 8 if binary else (size - 8) // 2)
        ring = debugger.read_memory(state["ring"], state["capacity"] * PROFILE_EVENT.size, chunk, window, binary)
        names = {}
        for index in range(state["capacity"]):
            fields = PROFILE_EVENT.unpack_from(ring, index * PROFILE_EVENT.size)
            name = fields[3]
            if (name and name not in names and fields[4] not in PROFILE_DRAW_LINKS and fields[4] not in PROFILE_CODE_NAMES
                    and fields[4] not in PROFILE_OBJECT_EVENTS and fields[4] not in PROFILE_RAW_NAME_EVENTS):
                names[name] = None
        for name in names:
            text = debugger.read_memory(name, PROFILE_NAME_BYTES, PROFILE_NAME_BYTES)
            names[name] = text.split(b"\0", 1)[0].decode(errors="replace")
        profile_read_auxiliary(lambda a, n: debugger.read_memory(a, n, chunk, window, binary), state)
        if started and not arguments.keep_recording:
            write_memory(debugger, address + PROFILE_REQUEST_OFFSET, struct.pack("<I", 2))
        status_text, _ = debugger.monitor("info")
        return state, ring, names, status_text

    lost_events = 0
    if mem is not None:
        def read_mem():
            state = read_profile_state(mem.read, address)
            if not state["recording"] and state["capacity"] == 0:
                fail("the title has not recorded: it ends no frames through XODK (SDL_GL_SwapWindow, the canvas, SDL's renderer, "
                     "gpu::FinishFrame) or xodk::profile::EndFrame. A title linked with an older XODK and drawing through the gpu:: API "
                     "alone ends none: build it with this SDK")
            # Freeze first (state block version 9): recording stops, the ring and the allocation tables keep their contents,
            # and the events, tables and snapshots read below are from the same end of the recording. The stop request
            # afterwards frees the tables.
            frozen = False
            if started and not arguments.keep_recording and state["recording"] and state.get("version", 0) >= 9:
                try:
                    profile_request(host, port, features, mem, address, PROFILE_REQUEST_FREEZE)
                    deadline = time.monotonic() + 1.0
                    while time.monotonic() < deadline:
                        time.sleep(0.01)
                        frozen_state = read_profile_state(mem.read, address)
                        if not frozen_state["recording"]:
                            state = frozen_state
                            frozen = True
                            break
                except (OSError, ConnectionError):
                    pass
            # A few events behind the title's write pointer while it records: the newest may not have reached memory yet.
            end = max(0, state["written"] - STREAM_GUARD_EVENTS) if state["recording"] else state["written"]
            events, names, lost = profile_mem_events(mem, state, last=end)
            profile_read_auxiliary(mem.read, state)
            if started and not arguments.keep_recording:
                try:
                    profile_request(host, port, features, mem, address, 2)
                except (OSError, ConnectionError):
                    pass
            return state, events, names, lost

        try:
            state, events, names, lost_events = read_mem()
        except ConnectionError as error:
            say(f"reading again ({error})")
            state, events, names, lost_events = read_mem()
        if lost_events:
            say(f"{lost_events} events could not be read cleanly and were left out")
        facts = profile_status_facts(host, port)
    else:
        try:
            state, ring, names, status_text = profile_session(host, port, read_ring, raise_errors=True)
        except ConnectionError as error:
            # Reads in flight at once have come back out of step in xemu (an answer the size of another request's): the
            # ring is read again over a new connection, one read at a time.
            say(f"reading the ring again, one read at a time ({error})")
            window = 1
            state, ring, names, status_text = profile_session(host, port, read_ring)
        events = decode_profile_ring(state, ring)
        facts = parse_status_line(status_text)
    return state, events, names, lost_events, facts


def profile_stream_capture(host, port, features, mem, address, arguments, started):
    """Follows the recorder's written pointer while the title runs (--stream, through OXOS-MEM?): every event is
    fetched as it comes, and a stretch the ring overwrote before it was fetched is kept in gaps as
    [fromSequence, toSequence]. With --draws and an event rate above STREAM_EVENT_RATE, sets the recorder's
    drawFrameInterval from the first second's rate. Returns (state, events, names, lost, gaps, facts)."""
    names, events, gaps = {}, [], []
    state = read_profile_state(mem.read, address)
    cursor = max(0, state["written"] - state["capacity"]) if state["recording"] else state["written"]
    lost_events = 0

    def drain():
        nonlocal cursor, lost_events
        current = read_profile_state(mem.read, address)
        for key in ("written", "frames", "recording", "triggered", "triggerFrame"):
            state[key] = current[key]
        end = max(0, current["written"] - STREAM_GUARD_EVENTS) if current["recording"] else current["written"]
        if end <= cursor:
            return
        batch, names_, lost = profile_mem_events(mem, current, first=cursor, last=end, names=names)
        lost_events += lost
        expected = cursor + 1
        for event in batch:
            if event["sequence"] > expected:
                gaps.append([expected, event["sequence"] - 1])
            expected = event["sequence"] + 1
        if expected <= end:
            gaps.append([expected, end])
        events.extend(batch)
        cursor = end

    started_at = time.monotonic()
    deadline = started_at + arguments.seconds
    interval_chosen = False
    while True:
        now = time.monotonic()
        if now >= deadline:
            break
        drain()
        now = time.monotonic()
        if arguments.draws and not interval_chosen and now - started_at >= 1.0:
            interval_chosen = True
            rate = len(events) / max(now - started_at, 0.001)
            if rate > STREAM_EVENT_RATE:
                interval = int(math.ceil(rate / STREAM_EVENT_RATE))
                profile_request(host, port, features, mem, address, PROFILE_REQUEST_DRAW_INTERVAL,
                                [(PROFILE_REQUESTED_DRAW_INTERVAL_OFFSET, interval)])
                say(f"{rate:.0f} events a second: draws are recorded in every {interval}th frame")
        time.sleep(min(0.02, max(0.0, deadline - time.monotonic())))
    # The resources as they are at the end: ask while recording, drain through the snapshot's frames.
    profile_request(host, port, features, mem, address, PROFILE_REQUEST_SNAPSHOT)
    snapshot_until = time.monotonic() + 0.5
    while time.monotonic() < snapshot_until:
        drain()
        time.sleep(0.02)
    # The auxiliary data before stopping (stopping frees the allocation records and pictures).
    pre = read_profile_state(mem.read, address)
    profile_read_auxiliary(mem.read, pre)
    if started and not arguments.keep_recording:
        try:
            profile_request(host, port, features, mem, address, 2)
        except (OSError, ConnectionError):
            pass
        freeze_until = time.monotonic() + 2.0
        post = pre
        while time.monotonic() < freeze_until:
            post = read_profile_state(mem.read, address)
            if not post["recording"]:
                break
            time.sleep(0.02)
        for key in ("written", "frames", "recording", "triggered", "triggerFrame"):
            pre[key] = post[key]
    state = pre
    for key in ("written", "frames", "recording", "triggered", "triggerFrame"):
        state[key] = pre[key]
    drain()
    facts = profile_status_facts(host, port)
    return state, events, names, lost_events, gaps, facts


def profile_frame_choice(arguments):
    """--frame's value: None (not used), "after-trigger", or N >= 1 (capture the Nth frame from now)."""
    if arguments.frame is None:
        return None
    value = str(arguments.frame).strip().lower()
    if value in ("after-trigger", "after_trigger"):
        return "after-trigger"
    try:
        count = int(value)
    except ValueError:
        fail(f"--frame {arguments.frame!r}: give N (the Nth frame from now) or after-trigger")
    if count < 1:
        fail("--frame N wants N of at least 1")
    return count


def service_sampler_depth(sampler):
    """Raises the sampler's scan depth after its first second when more than 5% of samples were cut."""
    if sampler is None:
        return
    depth = sampler.deeper_depth_needed()
    if depth is None:
        return
    say(f"more than 5% of the first second's samples had their scan cut: sampling again with depth={depth} KB")
    line = sampler.apply_depth(depth)
    if line is None or "error" in line:
        say(f"warning: could not restart the sampler at depth={depth} KB ({line or 'no answer'})")


# Capture presets (`--for`): the options and length each common question needs. Explicit options win over the preset.
PROFILE_PRESETS = {
    "quick": {"seconds": 5.0},
    "cpu": {"seconds": 5.0, "samples": 1000},
    "draws": {"seconds": 2.0, "draws": True, "samples": 1000},
    "gpu": {"seconds": 3.0, "frame": "1"},
    "memory": {"seconds": 8.0, "allocations": True},
    "hitch": {"seconds": 3.0, "frame": "after-trigger", "trigger_frame_ms": 25, "samples": 1000},
    "counters": {"seconds": 5.0, "counters": "cache", "samples": 1000},
}


# Findings that need a fix on a capture that holds its frame budget: memory that never comes back and broken sound.
PROFILE_OFF_FRAME_FINDINGS = ("leak", "software_mixing_cost", "stream_underruns")


def profile_apply_preset(arguments):
    """Fills a capture command's unset options from --for (quick when absent); explicit options win."""
    preset_name = getattr(arguments, "capture_for", None) or "quick"
    preset = PROFILE_PRESETS.get(preset_name)
    if preset is None:
        fail(f"--for {preset_name!r}: give one of {', '.join(PROFILE_PRESETS)}")
    if preset_name == "hitch" and getattr(arguments, "trigger_frame_ms", None) is None and getattr(arguments, "budget_ms", None):
        # A hitch is a frame of one and a half budgets: 25 ms at 60 fps, 50 ms for a 30 fps title.
        arguments.trigger_frame_ms = int(float(arguments.budget_ms) * 1.5 + 0.5)
    for key, value in preset.items():
        if getattr(arguments, key, None) is None:
            setattr(arguments, key, value)
    defaults = {"seconds": 5.0, "draws": False, "samples": 0, "sample_idle": False, "pictures": False,
                "allocations": False, "frame": None, "counters": None, "trigger_frame_ms": None}
    for key, value in defaults.items():
        if getattr(arguments, key, None) is None:
            setattr(arguments, key, value)
    arguments.capture_for = preset_name
    return arguments


def profile_auto_followup(report):
    """The one follow-up preset `profile auto` takes after its quick capture, or None."""
    verdict = report.get("verdict") or {}
    findings = report.get("findings") or []
    ids = {finding.get("id") for finding in findings}
    if "hitches" in ids and verdict.get("status") != "over_budget":
        return "hitch"
    if any(finding.get("category") == "memory" for finding in findings) and verdict.get("status") != "over_budget":
        return "memory"
    if ids & {"software_mixing_cost", "worker_thread_load"}:
        return "cpu"
    if verdict.get("status") == "over_budget":
        if ids & {"hitches"} and report.get("frames", {}).get("overBudget", 0) <= report.get("frames", {}).get("count", 1) * 0.2:
            return "hitch"
        if verdict.get("bottleneck") == "gpu":
            return "gpu"
        if report.get("draws", {}).get("count", 0) == 0 or not (report.get("cpu") or {}).get("samples"):
            return "draws"
        return None
    if any(finding.get("category") == "memory" for finding in findings):
        return "memory"
    return None


def profile_auto(arguments):
    """Quick capture, classify its report, take the one follow-up capture the verdict calls for, and print one report."""
    out_dir = pathlib.Path(arguments.out_dir or "build/profiles")
    out_dir.mkdir(parents=True, exist_ok=True)
    first = pathlib.Path(arguments.out) if arguments.out else out_dir / f"auto-{arguments.capture_for}.xprof"
    follow_target = out_dir / f"auto-{arguments.capture_for}.after.xprof"

    def capture(preset, out_path, counters=False):
        base = [sys.executable, os.path.abspath(__file__), "profile", "capture"]
        if arguments.debugger:
            base.append(arguments.debugger)
        base += ["--for", preset, "--out", str(out_path)]
        if arguments.symbols:
            base += ["--symbols", arguments.symbols]
        if arguments.seconds is not None:
            base += ["--seconds", str(arguments.seconds)]
        if arguments.budget_ms is not None:
            base += ["--budget-ms", str(arguments.budget_ms)]
        command = list(base)
        if counters:
            command += ["--counters", "cache"]
        result = subprocess.run(command, capture_output=True, text=True, timeout=180)
        if result.returncode != 0 and counters:
            # Hardware counters are optional: retry the follow-up without them on a console or debugger without them.
            result = subprocess.run(base, capture_output=True, text=True, timeout=180)
        if result.returncode != 0:
            fail((result.stderr or result.stdout or "capture failed").strip())
        if not (arguments.json or arguments.summary):
            sys.stdout.write(result.stdout)
        elif result.stdout:
            sys.stderr.write(result.stdout)
        return read_profile_capture(out_path)

    captured = capture(arguments.capture_for, first)
    report = profile_report_data(captured, arguments.budget_ms)
    followup = profile_auto_followup(report) if arguments.capture_for == "quick" else None
    final_path = first
    if followup:
        captured_after = capture(followup, follow_target, counters=(followup == "draws"))
        final_path = follow_target
        if not (arguments.json or arguments.summary):
            print(f"auto: quick capture {first} -> {followup} follow-up {follow_target}")
        else:
            sys.stderr.write(f"auto: quick capture {first} -> {followup} follow-up {follow_target}\n")
    profile_report(argparse.Namespace(capture=str(final_path), budget_ms=arguments.budget_ms,
                                      json=arguments.json, summary=arguments.summary))


def profile_features(arguments):
    """Prints the debugger's feature list as JSON, for the VS Code profile picker and scripts."""
    console = arguments.debugger or console_setting("XODK_CONSOLE") or fail("name the debugger, HOST[:PORT]")
    host, port = host_and_port(console, DEBUGGER_PORT)
    features = debugger_features(host, port)
    print(json.dumps({
        "version": features.version, "values": features.values,
        "supports": {
            "sample": features.supports("sample", 1), "pmc": features.supports("pmc", 1),
            "mem": features.supports("mem", 1), "memWrite": features.supports("mem", 2),
            "threads": features.supports("threads", 1), "switch": features.supports("switch", 1),
            "memory": features.supports("memory", 1), "logtimes": features.supports("logtimes", 1),
            "nv2a": features.supports("nv2a", 1), "gpusample": features.supports("gpusample", 1),
        },
    }))


def profile_capture(arguments):
    """Asks the running title to record (unless it does already), waits, then reads its ring through the debugger and
    writes a .xprof file: the events, their names and the clock, for `xodk profile report` and VS Code's view."""
    profile_apply_preset(arguments)
    console = arguments.debugger or console_setting("XODK_CONSOLE") or fail("name the debugger, HOST[:PORT]")
    host, port = host_and_port(console, DEBUGGER_PORT)
    symbols = pathlib.Path(arguments.symbols or "build/bin/main.exe")
    if not symbols.is_file():
        fail(f"no {symbols}: give the running title's main.exe with --symbols (build/bin/main.exe in its folder)")
    features = debugger_features(host, port)
    mem = None
    if features.supports("mem", 1):
        udp = debugger_udp_address(host, port)
        if udp is not None:
            mem = DebuggerMemory(*udp)
    symbols, address = profile_running_build(host, port, mem, symbols)
    # Draw records grow the event ring fast: size the ring for them unless the caller chose a size or reads a frozen
    # ring. A capture that still loses events says so and reports ring_overflowed.
    auto_ring = (not getattr(arguments, "from_ring", False) and getattr(arguments, "ring_bytes", None) is None
                 and (getattr(arguments, "draws", False) or getattr(arguments, "frame", None) is not None
                      or getattr(arguments, "pictures", False)))

    # Hardware counters: OXOS-PMC programs them before the title starts (so the recorder's rdpmc reads them) and
    # OXOS-SAMPLE carries their deltas when sampling; without sampling two OXOS-PMC info reads give the totals.
    counter_names, pmc, pmc_start, pmc_totals, pmc_seconds = None, None, None, None, None
    if arguments.counters:
        if arguments.from_ring:
            fail("--from-ring cannot be used with --counters")
        if not features.supports("pmc", 1):
            if "pmc" in features.values:
                fail(f"{debugger_name(host, port)}: no usable hardware counters on this machine (OXOS-FEATURES reports pmc=0)")
            fail(features.missing("pmc", 1, "hardware counters", debugger_name(host, port)))
        counter_names, counter_selects = profile_counter_setup(arguments.counters)
        udp = debugger_udp_address(host, port)
        if udp is None:
            fail(f"{host} does not resolve")
        pmc = PmcControl(*udp)
        try:
            pmc_state = pmc.set(*counter_selects)
        except ConnectionError as error:
            fail(f"{debugger_name(host, port)}: {error}")
        if not pmc_state.get("on"):
            fail(f"{debugger_name(host, port)}: OXOS-PMC set {counter_selects[0]:08x} {counter_selects[1]:08x} left the counters off")
        atexit.register(pmc.off)
        say(f"counting {counter_names[0]} and {counter_names[1]} (selects {counter_selects[0]:08x} {counter_selects[1]:08x})")

    frame_choice = profile_frame_choice(arguments)
    frame_selected = frame_choice is not None
    after_trigger = frame_choice == "after-trigger"
    frame_delay = frame_choice - 1 if isinstance(frame_choice, int) else 0
    if after_trigger and not arguments.trigger_frame_ms:
        fail("--frame after-trigger needs --trigger-frame-ms MS")
    if arguments.frame_draws is not None and not (1 <= arguments.frame_draws <= 8191):
        fail("--frame-draws wants a limit from 1 to 8191")
    needs_frame_fields = after_trigger or frame_delay > 0 or arguments.frame_draws is not None
    frame_values = []
    if frame_selected and after_trigger:
        frame_values.append((PROFILE_REQUESTED_CAPTURE_TRIGGER_OFFSET, 1))
    elif frame_selected and frame_delay > 0:
        frame_values.append((PROFILE_REQUESTED_CAPTURE_SKIP_OFFSET, frame_delay))
    if arguments.frame_draws is not None:
        frame_values.append((PROFILE_REQUESTED_CAPTURE_DRAWS_OFFSET, arguments.frame_draws))
    options = ((PROFILE_OPTION_DRAWS if arguments.draws or frame_selected or arguments.pictures else 0)
               | (PROFILE_OPTION_CAPTURE_FRAME if frame_selected else 0) | (PROFILE_OPTION_PICTURES if arguments.pictures else 0)
               | (PROFILE_OPTION_ALLOCATIONS if arguments.allocations else 0)
               | (PROFILE_OPTION_COUNTERS if counter_names else 0))
    if auto_ring:
        arguments.ring_bytes = 16 * 1024 * 1024
        say("draw records: ring sized to 16 MB for this capture")
    if arguments.from_ring:
        if arguments.stream or arguments.trigger_frame_ms or arguments.samples:
            fail("--from-ring cannot be used with --stream, --trigger-frame-ms or --samples")
        state = profile_first_state(host, port, mem, address, symbols)
        if state["capacity"] == 0:
            fail("the title has not recorded: it ends no frames through XODK (SDL_GL_SwapWindow, the canvas, SDL's renderer) "
                 "or xodk::profile::EndFrame")
        started = False
    else:
        state = profile_first_state(host, port, mem, address, symbols)
        started = not state["recording"]
    answered = True
    if started and not arguments.from_ring:
        if arguments.allocations and state["version"] < 3:
            fail("the title was built with an XODK whose profiler does not record allocations: rebuild it")
        if needs_frame_fields and state["version"] < 10:
            fail("the title was built with an XODK whose profiler has no frame selection or capture draw limit: rebuild it")
        values = [(PROFILE_REQUESTED_OPTIONS_OFFSET, options)]
        if state["version"] >= 8:
            values.append((PROFILE_REQUESTED_DRAW_INTERVAL_OFFSET, 1))
        values.extend(frame_values)
        ring = profile_start_recording(host, port, features, mem, address, values, arguments.ring_bytes or 0, shrink=auto_ring)
        answered = ring is not None
        if auto_ring and ring is not None and ring != arguments.ring_bytes:
            say(f"draw records: ring sized to {ring // (1024 * 1024) if ring else 2} MB, the most the title had room for")

    # The title's code (unwind rows, line tables), for the stacks of CPU samples, file calls and allocations and the draws'
    # call sites.
    code, sampler = TitleCode(symbols), None
    # CPU samples from OXOS's sampler, read while the title records; their stacks walked afterwards with main.exe.
    if arguments.samples:
        missing = features.missing("sample", 1, "CPU samples", debugger_name(host, port))
        if missing:
            fail(missing)
        try:
            sample_address = socket.gethostbyname(host)
        except OSError as error:
            fail(f"{host}: {error}")
        words = arguments.sample_words or (16 if arguments.sample_scan else 64)
        keep_seconds = arguments.seconds if arguments.trigger_frame_ms else 0.0
        sampler = CpuSampler(sample_address, xemu_debugger_discovery_port(console) or DISCOVERY_PORT, arguments.samples, words, arguments.sample_scan,
                             (code.text_start, code.text_start + len(code.text)), arguments.sample_depth, keep_seconds=keep_seconds,
                             pmc=counter_names is not None, mode="all" if arguments.sample_idle else "title",
                             auto_depth=arguments.sample_scan > 0 and arguments.sample_depth == 0,
                             gpu=features.supports("gpusample", 1) and not arguments.from_ring)
        line = sampler.start()
        sampler.start_line = line
        if line is None or "error" in line:
            fail(f"{debugger_name(host, port)} does not sample ({line or 'no answer to OXOS-SAMPLE'})")
        scan = f" and a scan of up to {sampler.scan} more" if sampler.scan else ""
        depth = re.search(r"depth=(\d+)", line or "")
        scan += f", {depth.group(1)} KB up the stack" if sampler.scan and depth else ""
        say(f"sampling at {arguments.samples} Hz, {sampler.words} stack words a sample{scan}")
    if arguments.from_ring:
        say("reading what the ring holds")
    else:
        say("the title was recording already" if not started else "the title is recording" if answered
            else "warning: the title has not answered the request to record (it starts at its next frame, and ends none yet)")
    if pmc is not None and not arguments.samples:
        try:
            pmc_start = pmc.info()
        except ConnectionError as error:
            fail(f"{debugger_name(host, port)}: {error}")
    thread_address = None
    threads_start = threads_end = None
    if features.supports("threads", 1) and not arguments.from_ring:
        thread_address = debugger_udp_address(host, port)
        if thread_address is not None:
            try:
                threads_start = debugger_threads(*thread_address)
            except (OSError, ConnectionError) as error:
                say(f"warning: could not read the thread list ({error})")

    def read_thread_list():
        if threads_start is None or thread_address is None:
            return None
        try:
            return debugger_threads(*thread_address)
        except (OSError, ConnectionError) as error:
            say(f"warning: could not read the thread list at the capture's end ({error})")
            return None

    switch_recorder = None
    if features.supports("switch", 1) and not arguments.from_ring:
        switch_address = thread_address or debugger_udp_address(host, port)
        if switch_address is not None:
            candidate = SwitchRecorder(*switch_address)
            line = candidate.start(pmc=counter_names is not None)
            words = (line or "").split()
            status = words[1] if len(words) > 1 else ""
            if line and status == "on":
                switch_recorder = candidate
                say("thread switches on" + (" with counter snapshots" if counter_names is not None else ""))
                atexit.register(switch_recorder.stop)
            else:
                if line is not None:
                    say(f"warning: thread switches were not started ({line})")
                candidate.close()
    gaps = []
    lost_events = 0
    if arguments.stream:
        if arguments.trigger_frame_ms:
            if sampler:
                sampler.stop()
            fail("--stream and --trigger-frame-ms cannot be used together")
        if mem is None:
            if sampler:
                sampler.stop()
            fail(features.missing("mem", 1, "streaming a capture", debugger_name(host, port)))
        state, events, names, lost_events, gaps, facts = profile_stream_capture(host, port, features, mem, address, arguments, started)
        threads_end = read_thread_list()
        if sampler:
            say(f"the sampler: {sampler.stop() or 'no answer to stop'}")
    elif arguments.from_ring:
        state, events, names, lost_events, facts = profile_read_capture(host, port, features, mem, address, started, arguments)
    else:
        if arguments.trigger_frame_ms:
            if state["version"] < 6:
                if sampler:
                    sampler.stop()
                fail("the title was built with an XODK whose profiler has no rolling-buffer trigger: rebuild it")
            after_frames = max(0, arguments.after_frames)
            if after_trigger and after_frames < 3:
                say("recording 3 frames after the slow frame so the captured frame's GPU reports arrive")
                after_frames = 3
            profile_request(host, port, features, mem, address, PROFILE_REQUEST_TRIGGER,
                            [(PROFILE_TRIGGER_MS_OFFSET, int(arguments.trigger_frame_ms)),
                             (PROFILE_TRIGGER_AFTER_OFFSET, after_frames)])
            say(f"waiting for a frame over {arguments.trigger_frame_ms} ms (up to {arguments.timeout:g} s)"
                + ("" if mem is not None else "; each poll stops the title for a moment"))
            deadline = time.monotonic() + arguments.timeout
            poll = 0.1 if mem is not None else 1.0
            current = profile_read_state(host, port, mem, address)
            while not current["triggered"] and current["recording"] and time.monotonic() < deadline:
                time.sleep(poll)
                service_sampler_depth(sampler)
                current = profile_read_state(host, port, mem, address)
            if not current["triggered"]:
                if sampler:
                    sampler.stop()
                if started and not arguments.keep_recording:
                    try:
                        profile_request(host, port, features, mem, address, 2)
                    except (OSError, ConnectionError):
                        pass
                fail(f"no frame longer than {arguments.trigger_frame_ms} ms ended within {arguments.timeout:g} s"
                     + ("" if current["recording"] else " (the title stopped recording)"))
            say(f"frame {current['triggerFrame']} was over {arguments.trigger_frame_ms} ms; recording goes on for {arguments.after_frames} frames")
            frozen_by = time.monotonic() + 5.0
            while current["recording"] and time.monotonic() < frozen_by:
                time.sleep(0.05)
                current = profile_read_state(host, port, mem, address)
            if current["recording"]:
                say("the recorder is still recording after the trigger")
            threads_end = read_thread_list()
            if sampler:
                say(f"the sampler: {sampler.stop() or 'no answer to stop'}")
        else:
            deadline = time.monotonic() + arguments.seconds
            while time.monotonic() < deadline:
                time.sleep(min(0.1, max(0.0, deadline - time.monotonic())))
                service_sampler_depth(sampler)
            if sampler:
                say(f"the sampler: {sampler.stop() or 'no answer to stop'}")

        # The resources as they are at the end, recorded at the title's next frames (a few tenths of a second).
        profile_request(host, port, features, mem, address, PROFILE_REQUEST_SNAPSHOT)
        time.sleep(0.5)
        threads_end = read_thread_list()

        state, events, names, lost_events, facts = profile_read_capture(host, port, features, mem, address, started, arguments)
    if switch_recorder is not None:
        if switch_recorder.stop() is None:
            say("warning: no answer to OXOS-SWITCH stop")
    if not events:
        fail("the ring holds no events: the title ended no frame while recording")
    if pmc is not None:
        if not arguments.samples and pmc_start is not None:
            try:
                pmc_end = pmc.info()
            except ConnectionError as error:
                fail(f"{debugger_name(host, port)}: {error}")
            if pmc_start.get("on") and pmc_end.get("on"):
                pmc_totals = [(pmc_end["c0"] - pmc_start["c0"]) & 0xFFFFFFFFFF, (pmc_end["c1"] - pmc_start["c1"]) & 0xFFFFFFFFFF]
                tsc_hz = (features.tsc_khz() or 733333) * 1000
                pmc_seconds = max(0, pmc_end["tsc"] - pmc_start["tsc"]) / tsc_hz
        pmc.off()
        pmc.close()
    name_list = [""] + sorted(set(names.values()))
    name_index = {address_: name_list.index(text) for address_, text in names.items()}
    frame_table, call_stacks = CodeFrames(), []

    def name_of(text):
        if text not in name_index:
            name_index[text] = len(name_list)
            name_list.append(text)
        return name_index[text]

    def walk_copy(data, offset):
        eip, esp, ebp, count, _ = PROFILE_STACK_COPY.unpack_from(data, offset)
        words = list(struct.unpack_from(f"<{min(count, PROFILE_STACK_WORDS)}I", data, offset + PROFILE_STACK_COPY.size))
        return code.walk(eip, esp, ebp, words, True)

    # The stacks of file calls by their number (FILE_CALL_BEGIN's value), as indexes into callStacks plus 1.
    walked_stacks = {}
    data = state.get("stackData") or b""
    for offset in range(0, len(data) - PROFILE_STACK_SLOT_BYTES + 1, PROFILE_STACK_SLOT_BYTES):
        number = struct.unpack_from("<I", data, offset)[0]
        if number:
            walked_stacks[number] = walk_copy(data, offset + 8)
    held = []
    data = state.get("allocationData") or b""
    slot_bytes = PROFILE_ALLOCATION_SLOT_BYTES_V9 if state["version"] >= 9 else PROFILE_ALLOCATION_SLOT_BYTES
    copy_offset = 20 if state["version"] >= 9 else 16
    for offset in range(0, len(data) - slot_bytes + 1, slot_bytes):
        held_address, held_bytes, _, frame = struct.unpack_from("<4I", data, offset)
        if held_address:
            held.append((held_bytes, frame, walk_copy(data, offset + copy_offset)))
    churn_sites = []
    data = state.get("allocationSiteData") or b""
    for offset in range(0, len(data) - PROFILE_ALLOCATION_SITE_BYTES + 1, PROFILE_ALLOCATION_SITE_BYTES):
        key, allocations, allocated_bytes, frees, freed_bytes, _ = PROFILE_ALLOCATION_SITE.unpack_from(data, offset)
        if key:
            churn_sites.append((allocations, allocated_bytes, frees, freed_bytes, walk_copy(data, offset + PROFILE_ALLOCATION_SITE.size)))
    code.locate({frame - 1 for frames in list(walked_stacks.values()) + [entry[2] for entry in held]
                 + [entry[4] for entry in churn_sites] for frame in frames if frame is not None and frame != TitleCode.DEEPER})
    stack_numbers = {}
    for number, frames in walked_stacks.items():
        stack_numbers[number] = len(call_stacks) + 1
        call_stacks.append(frame_table.of_stack(code, frames))
    # The draws' call sites (the line that called the GL) and the calls that made resources.
    code.locate({event["name"] - 1 for event in events if event["type"] in PROFILE_CODE_NAMES and event["name"]})
    draw_sites = {}
    for event in events:
        if event["type"] in PROFILE_CODE_NAMES and event["name"] and event["name"] not in draw_sites:
            draw_sites[event["name"]] = name_of(profile_site_label(code.describe(event["name"], True)))

    def event_name(event):
        if event["type"] in PROFILE_OBJECT_EVENTS:
            return event["name"]
        if event["type"] in PROFILE_RAW_NAME_EVENTS:
            return event["name"]
        if event["type"] in PROFILE_CODE_NAMES:
            return draw_sites.get(event["name"], 0)
        return 0 if event["type"] in PROFILE_DRAW_LINKS else name_index.get(event["name"], 0)

    def event_value(event):
        if event["type"] in (PROFILE_FILE_BEGIN, PROFILE_BLOCK_BEGIN):
            return stack_numbers.get(event["value"], 0)
        return profile_event_value(event)
    capture = {"format": "xodk-profile", "version": 1, "cyclesPerSecond": state["cyclesPerSecond"],
               "title": facts.get("title_name") or facts.get("title", ""), "console": facts.get("name", host),
               "kernel": facts.get("kernel", ""), "capturedAt": time.strftime("%Y-%m-%d %H:%M:%S"), "titleFolder": str(code.title_folder),
               "overwritten": max(0, state["written"] - state["capacity"]), "names": name_list}
    if state["version"] >= 12 and state.get("pushBufferSize"):
        capture["pushBuffer"] = {"base": state["pushBufferBase"], "size": state["pushBufferSize"]}
    capture["captureOptions"] = {
        "preset": arguments.capture_for, "seconds": arguments.seconds, "draws": bool(options & PROFILE_OPTION_DRAWS), "samples": arguments.samples or 0,
        "frame": frame_selected, "pictures": bool(options & PROFILE_OPTION_PICTURES),
        "allocations": bool(options & PROFILE_OPTION_ALLOCATIONS), "counters": list(counter_names) if counter_names else [],
        "stream": bool(arguments.stream), "triggerFrameMs": int(arguments.trigger_frame_ms) if arguments.trigger_frame_ms else 0,
        "fromRing": bool(arguments.from_ring), "sampleIdle": bool(arguments.sample_idle),
        "sampleScan": arguments.sample_scan or 0,
    }
    if features.values:
        capture["debuggerFeatures"] = dict(features.values)
    omitted = []
    if not arguments.from_ring and features.values:
        if not features.supports("switch", 1):
            omitted.append("exact per-thread CPU rows (no switch hook in the kernel or debugger)")
        if not features.supports("threads", 1):
            omitted.append("the debugger thread table")
        if not features.supports("memory", 1):
            omitted.append("the kernel and extensions memory breakdown")
        if not features.supports("logtimes", 1):
            omitted.append("console log lines with timestamps")
        if arguments.samples and not features.supports("gpusample", 1):
            omitted.append("GPU get/put fields (GPU lane and whole-run GPU time)")
        if not features.supports("nv2a", 1):
            omitted.append("the hardware target check (OXOS-NV2A? tiles)")
    if omitted:
        capture["omittedFeatures"] = omitted
        for line in omitted:
            say(f"left out: {line}")
    facts_name = str(facts.get("name") or "")
    capture["isXemu"] = bool(os.environ.get("XODK_TARGET") == "xemu" or "xemu" in facts_name.lower() or "xemu" in host.lower()
                             or os.environ.get("XODK_EMULATOR"))
    capture_events, log_entries = [], []
    log_data, log_size, log_written = state.get("logData") or b"", state.get("logSize") or 0, state.get("logWritten") or 0
    for index, event in enumerate(events):
        fields = [event["sequence"], event["time"], event["thread"], event["type"], event_name(event), event_value(event), event["extra"]]
        capture_events.append(fields)
        if event["type"] == PROFILE_LOG_EVENT:
            position, length = fields[5]
            log_entries.append([index, profile_log_entry(log_data, log_size, log_written, position, length)])
    capture["events"] = capture_events
    if arguments.budget_ms is not None:
        capture["budgetMs"], capture["budgetSource"] = float(arguments.budget_ms), "--budget"
    else:
        capture["budgetMs"], capture["budgetSource"] = profile_budget(capture_events, facts.get("video", ""))
    if lost_events:
        capture["lostEvents"] = lost_events
    if gaps:
        capture["gaps"] = gaps
    if counter_names and not arguments.samples and pmc_totals is not None:
        capture["pmc"] = {"events": list(counter_names), "totals": pmc_totals, "seconds": pmc_seconds}
    if state.get("threadTable") is not None:
        capture["threads"] = state["threadTable"]
    if state["version"] >= 5:
        capture["log"] = log_entries
    if switch_recorder is not None:
        capture["switches"] = [[record[0], record[1], record[2], record[3], record[4]]
                               + ([record[7], record[8]] if record[7] is not None else [])
                               for record in switch_recorder.records]
        if switch_recorder.dropped:
            capture["switchDropped"] = switch_recorder.dropped
        say(f"{len(switch_recorder.records)} thread switches" + (f", {switch_recorder.dropped} dropped" if switch_recorder.dropped else ""))
    memory_snapshots = []
    data = state.get("memorySnapshotData") or b""
    for offset in range(0, len(data) - PROFILE_MEMORY_SNAPSHOT_BYTES + 1, PROFILE_MEMORY_SNAPSHOT_BYTES):
        values = PROFILE_MEMORY_SNAPSHOT.unpack_from(data, offset)
        if values[0] == 0:
            continue
        keys = ("time", "snapshot", "frame", "titleImageBytes", "heapUsedBytes", "heapFreeBytes", "heapLargestFreeBytes",
                "heapFreeBlocks", "gpuHeapUsedBytes", "gpuHeapReservedBytes", "gpuHeapLargestFreeBytes", "gpuHeapAllocations",
                "gpuHeapRegions", "profilerBytes", "freeMemoryBytes", "totalMemoryBytes")
        entry = dict(zip(keys, values[:16]))
        entry["heapHistogram"] = list(values[16:24])
        entry["gpuHistogram"] = list(values[24:32])
        memory_snapshots.append(entry)
    if memory_snapshots:
        memory_snapshots.sort(key=lambda entry: entry["time"])
        capture["memorySnapshots"] = memory_snapshots
    if held or state.get("allocations"):
        capture["allocations"] = {"made": state["allocationsMade"], "untracked": state["allocationsUntracked"],
                                  "bytesMade": state["allocationBytesMade"], "records": state["allocationSlots"], "outstanding": []}
        for held_bytes, frame, frames in held:
            capture["allocations"]["outstanding"].append([held_bytes, frame, len(call_stacks)])
            call_stacks.append(frame_table.of_stack(code, frames))
        if churn_sites:
            capture["allocations"]["churn"] = []
            for allocations, allocated_bytes, frees, freed_bytes, frames in churn_sites:
                capture["allocations"]["churn"].append([allocations, allocated_bytes, frees, freed_bytes, len(call_stacks)])
                call_stacks.append(frame_table.of_stack(code, frames))
        say(f"{state['allocationsMade']} allocations while recording, {len(held)} outstanding"
            + (f", {state['allocationsUntracked']} more with no record" if state["allocationsUntracked"] else ""))
    if state.get("pictureData"):
        # The pictures one after another, each found by the size at its start: [offset, width, height, base64 pixels].
        data, offset, items = state["pictureData"], 0, []
        while offset + 4 <= len(data):
            width, height = struct.unpack_from("<2H", data, offset)
            if not width or not height or offset + 4 + width * height * 2 > len(data):
                break
            items.append([offset, width, height, base64.b64encode(data[offset + 4:offset + 4 + width * height * 2]).decode()])
            offset += 4 + width * height * 2
        capture["pictures"] = {"format": "RGB565", "items": items}
        sizes = sorted({f"{item[1]} x {item[2]}" for item in items})
        say(f"{len(items)} pictures of the frame's draws ({', '.join(sizes)})")
    if sampler and arguments.raw_samples:
        write_raw_samples(arguments.raw_samples, sampler, code)
        say(f"the sampler's raw records in {arguments.raw_samples}")
    kernel_symbols = None
    kernel_file = arguments.kernel_symbols or local_setting("XODK_KERNEL_SYMBOLS")
    if kernel_file:
        kernel_symbols = KernelSymbols(kernel_file)
        if not kernel_symbols.matches(facts.get("kernel", "")):
            say(f"warning: {kernel_file} is kernel {kernel_symbols.version}, the console runs {facts.get('kernel', '?')}: "
                "kernel functions are not named")
            kernel_symbols = None
        elif kernel_symbols.version is not None:
            say(f"kernel symbols from {kernel_file} (kernel {kernel_symbols.version})")
    if threads_end is None and threads_start is not None:
        threads_end = read_thread_list()
    merged_threads = profile_merge_threads(state.get("threadTable"), threads_start, threads_end, code, kernel_symbols)
    if merged_threads is not None:
        capture["threads"] = merged_threads
    if features.supports("memory", 1) and not arguments.from_ring:
        memory_address = thread_address or debugger_udp_address(host, port)
        if memory_address is not None:
            try:
                oxos_memory = debugger_memory(*memory_address)
            except (OSError, ConnectionError) as error:
                say(f"warning: could not read the kernel's memory figures ({error})")
            else:
                if oxos_memory:
                    capture["oxosMemory"] = oxos_memory
    if features.supports("logtimes", 1) and not arguments.from_ring and events:
        log_address = thread_address or debugger_udp_address(host, port)
        if log_address is not None:
            title_lines = {text for _, text in capture.get("log", [])}
            console_log = debugger_console_log(*log_address, events[0]["time"], events[-1]["time"])
            if console_log:
                kept = [[time_, text] for time_, text in console_log if text not in title_lines]
                if kept:
                    capture["consoleLog"] = kept
    if features.supports("nv2a", 1) and not arguments.from_ring:
        nv2a_address = thread_address or debugger_udp_address(host, port)
        if nv2a_address is not None:
            answer = profile_nv2a_query(*nv2a_address)
            if answer:
                parsed = profile_parse_nv2a_answer(answer)
                if parsed:
                    capture["nv2aHardware"] = parsed
    if sampler:
        stops = [] if arguments.walk_report else None
        stacks, samples, levels, deltas = profile_cpu_stacks(sampler.samples, code, sampler.words, frame_table, sampler.scan > 0, stops,
                                                             kernel_symbols=kernel_symbols, pmc=counter_names is not None)
        if counter_names is not None and not sampler.pmc_header:
            fail(f"{debugger_name(host, port)}: the sampler's records carry no counter deltas (does it support pmc?)")
        if stops is not None:
            for stop in stops:
                located = code.describe(int(stop["function"], 16), False)
                stop["functionName"] = f"{located[0][0]} ({located[0][1]})" if located else "?"
            pathlib.Path(arguments.walk_report).write_text(json.dumps(stops, default=str) + "\n")
            say(f"{len(stops)} walks that stopped short, why, in {arguments.walk_report}")
        # stacks: the functions' names (as before code frames); frameStacks: the same frames with their lines.
        capture["cpuSamples"] = {"hz": arguments.samples, "words": sampler.words, "scan": sampler.scan, "mode": sampler.mode,
                                 "dropped": sampler.dropped,
                                 "stacks": [[name_of(frame_table.frames[index][0]) for index in stack] for stack in stacks],
                                 "frameStacks": stacks, "samples": samples, "levels": levels}
        eips = []
        for record in sampler.samples:
            try:
                eips.append(SAMPLE.unpack_from(record)[1])
            except struct.error:
                eips.append(0)
        if len(eips) == len(samples):
            capture["cpuSamples"]["eips"] = eips
        cut = 0
        for record in sampler.samples:
            try:
                if SAMPLE.unpack_from(record)[8] & 0x01:
                    cut += 1
            except struct.error:
                pass
        if cut:
            capture["cpuSamples"]["stackCut"] = cut
        gpu_values = profile_sample_gpu_fields(sampler.samples, pmc=counter_names is not None)
        if any(value is not None for value in gpu_values):
            capture["cpuSamples"]["gpu"] = gpu_values
        if counter_names is not None:
            capture["cpuSamples"]["counters"] = {"events": list(counter_names), "deltas": deltas}
        say(f"{len(samples)} CPU samples, {len(stacks)} different stacks" + (f", {sampler.dropped} dropped" if sampler.dropped else ""))
        # The sampler counts the ticks it had no ring for: OXOS allocates the ring (256 KB of system memory) when sampling
        # starts and tries again every second.
        missed = re.search(r"missed=(\d+)", sampler.stop_line or "")
        if not samples and missed and int(missed.group(1)):
            say(f"warning: the console's sampler had no memory for its ring (256 KB): {missed.group(1)} samples were due and none "
                "was kept. Free memory in the title, or capture a scene that uses less, and capture again.")
    if frame_table.frames:
        capture["codeFrames"] = [[name_of(function), name_of(location), kind] for function, location, kind in frame_table.frames]
        capture["callStacks"] = call_stacks
    if getattr(arguments, "out", None):
        out = pathlib.Path(arguments.out)
    else:
        out = pathlib.Path("build/profiles") / (
            f"{arguments.label}.xprof" if getattr(arguments, "label", None) else time.strftime("profile-%Y%m%d-%H%M%S.xprof"))
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(capture, separators=(",", ":")) + "\n")
    say(f"{len(events)} events ({state['frames']} frames) in {out}")
    if capture.get("overwritten"):
        say(f"warning: {capture['overwritten']} events were lost to ring overflow; the capture is incomplete "
            f"(use --stream or --for draws on a current debugger)")
    report = profile_report_data(capture, arguments.budget_ms)
    verdict = report.get("verdict") or {}
    performance = [finding for finding in report.get("findings") or [] if finding.get("category") != "capture"]
    print(f"Verdict: {verdict.get('summary', '')}")
    if performance:
        top = performance[0]
        where = (top.get("where") or [""])[0]
        print(f"Top finding: {top['id']} - {top['summary']}" + (f" ({where})" if where else ""))
    else:
        print("Top finding: none")
    print(f"Read it: bin/xodk profile report {out}")
    print(f"Compare after a fix: bin/xodk profile compare {out} after.xprof")
    if has_check_limits(arguments):
        failures = profile_check_failures(report, arguments)
        print(json.dumps(failures))
        if failures:
            sys.exit(1)


def profile_live(arguments):
    """Follows the running title without stopping it: one line per frame from the frame summary ring, and once a
    second the spans that ended in that second from the event ring (`--json-lines` for the view; plain text otherwise).
    Starts recording if the title is not recording, and stops it at the end only if it started it."""
    console = arguments.debugger or console_setting("XODK_CONSOLE") or fail("name the debugger, HOST[:PORT]")
    host, port = host_and_port(console, DEBUGGER_PORT)
    symbols = pathlib.Path(arguments.symbols or "build/bin/main.exe")
    if not symbols.is_file():
        fail(f"no {symbols}: give the running title's main.exe with --symbols (build/bin/main.exe in its folder)")
    features = debugger_features(host, port)
    missing = features.missing("mem", 1, "the live view", debugger_name(host, port))
    if missing:
        fail(missing)
    udp = debugger_udp_address(host, port)
    if udp is None:
        fail(f"{host} does not resolve")
    mem = DebuggerMemory(*udp)
    symbols, address = profile_running_build(host, port, mem, symbols)
    facts = profile_status_facts(host, port)
    state = read_profile_state(mem.read, address)
    if state["version"] < 7:
        fail("the title was built with an XODK whose profiler has no frame summary ring: rebuild it")
    started = not state["recording"]
    if started:
        # The title starts at its next frame and resets the ring's counters: read the state once it is recording.
        if profile_start_recording(host, port, features, mem, address, [(PROFILE_REQUESTED_OPTIONS_OFFSET, 0)]) is not None:
            state = read_profile_state(mem.read, address)
    # The budget: --budget, else the title's own (its FRAME_BUDGET events, read as the spans are; the console's
    # over-budget flag already uses it), else the display's frame period.
    if arguments.budget_ms is not None:
        budget_ms, budget_source = float(arguments.budget_ms), "--budget"
    else:
        budget_ms, budget_source = profile_budget([], facts.get("video", ""))
    cycles_per_second = state["cyclesPerSecond"] or 1
    title = facts.get("title_name") or facts.get("title", "")
    hello = {"type": "start", "title": title, "console": facts.get("name", host), "budgetMs": budget_ms,
             "budgetSource": budget_source, "cyclesPerSecond": cycles_per_second}
    if arguments.json_lines:
        print(json.dumps(hello), flush=True)
    else:
        say(f"live: {title or 'the title'} on {hello['console']}, budget {budget_ms:g} ms ({budget_source}) (Ctrl-C to stop)")
    stop = threading.Event()
    previous_handlers = {}

    def request_stop(signum, frame):
        stop.set()

    for signum in (signal.SIGINT, signal.SIGTERM):
        previous_handlers[signum] = signal.signal(signum, request_stop)

    def stop_at_request():
        """A `stop` line on standard input ends the capture as Ctrl-C does: how VS Code's live view ends the one it
        started, as Windows has no signal that asks a program to end. Read from the descriptor itself, so that no
        lock of sys.stdin is held when the tool ends for another reason."""
        pending = b""
        try:
            descriptor = sys.stdin.fileno()
            while chunk := os.read(descriptor, 256):
                pending += chunk
                *lines, pending = pending.split(b"\n")
                if any(line.strip() == b"stop" for line in lines):
                    stop.set()
                    return
        except (OSError, ValueError):
            pass

    if arguments.json_lines and sys.stdin is not None and not sys.stdin.isatty():
        threading.Thread(target=stop_at_request, daemon=True).start()
    names = {}
    frame_cursor = max(0, state["frameSummaryWritten"] - state["frameSummarySlots"]) if state["frameSummaryWritten"] else 0
    event_cursor = max(0, state["written"] - state["capacity"]) if state["recording"] else state["written"]
    open_spans = {}
    span_totals = {}
    second = 0
    deadline = time.monotonic() + arguments.seconds if arguments.seconds and arguments.seconds > 0 else None
    next_spans = time.monotonic() + 1.0

    def emit_spans():
        nonlocal event_cursor, second, budget_ms, budget_source
        cur = read_profile_state(mem.read, address)
        end = max(0, cur["written"] - STREAM_GUARD_EVENTS) if cur["recording"] else cur["written"]
        if end > event_cursor:
            batch, _, _ = profile_mem_events(mem, cur, first=event_cursor, last=end, names=names)
            for event in batch:
                thread = event["thread"]
                if event["type"] == PROFILE_FRAME_BUDGET_EVENT and arguments.budget_ms is None:
                    value = event["value"] if isinstance(event["value"], (int, float)) else 0
                    if value > 0:
                        budget_ms, budget_source = round(value / 1000.0, 2), "set by the title"
                    else:
                        budget_ms, budget_source = profile_budget([], facts.get("video", ""))
                    if arguments.json_lines:
                        print(json.dumps({"type": "budget", "budgetMs": budget_ms, "budgetSource": budget_source}), flush=True)
                    else:
                        say(f"budget {budget_ms:g} ms ({budget_source})")
                elif event["type"] == 2:
                    open_spans.setdefault(thread, []).append((event["name"], event["time"]))
                elif event["type"] == 3:
                    stack = open_spans.get(thread)
                    if stack:
                        name_address, began = stack.pop()
                        name = names.get(name_address, f"0x{name_address:08x}") if name_address else "(unnamed)"
                        span_totals[name] = span_totals.get(name, 0.0) + (event["time"] - began) * 1000.0 / cycles_per_second
            event_cursor = end
        line = {"type": "spans", "second": second, "spans": dict(sorted(span_totals.items(), key=lambda item: -item[1]))}
        second += 1
        span_totals.clear()
        if arguments.json_lines:
            print(json.dumps(line), flush=True)
        else:
            say("spans this second: " + (", ".join(f"{name} {milliseconds_:.2f} ms" for name, milliseconds_ in list(line["spans"].items())[:8]) or "none"))

    error_text = None
    try:
        while not stop.is_set() and (deadline is None or time.monotonic() < deadline):
            state = read_profile_state(mem.read, address)
            slots = state["frameSummarySlots"]
            written = state["frameSummaryWritten"]
            if slots and written:
                start = max(frame_cursor, max(0, written - slots))
                frame_cursor = start
                records = profile_frame_summaries(mem, state, first=start)
                for offset, record in enumerate(records):
                    index = start + offset
                    if record["frame"] != index + 1:
                        break  # torn or stale: read it again on the next poll
                    line = {"type": "frame", "frame": record["frame"], "endTime": record["endTime"],
                            "milliseconds": record["frameCycles"] * 1000.0 / cycles_per_second,
                            "waitMilliseconds": record["waitCycles"] * 1000.0 / cycles_per_second,
                            "gpuMilliseconds": record["gpuNanoseconds"] / 1e6, "draws": record["draws"],
                            "freeMemory": record["freeMemory"], "flags": record["flags"]}
                    if arguments.json_lines:
                        print(json.dumps(line), flush=True)
                    else:
                        print(f"frame {line['frame']}: {line['milliseconds']:.2f} ms, wait {line['waitMilliseconds']:.2f} ms, "
                              f"GPU {line['gpuMilliseconds']:.2f} ms, {line['draws']} draws, {line['freeMemory'] / 1024:.0f} KB free"
                              + (" OVER BUDGET" if (line["milliseconds"] > budget_ms * 1.03 if arguments.budget_ms is not None
                                                    else line["flags"] & 1) else ""), flush=True)
                    frame_cursor = index + 1
            if time.monotonic() >= next_spans:
                emit_spans()
                next_spans += 1.0
                while next_spans < time.monotonic():
                    next_spans += 1.0
            wait = min(0.05, max(0.0, next_spans - time.monotonic()))
            if deadline is not None:
                wait = min(wait, max(0.0, deadline - time.monotonic()))
            time.sleep(wait)
    except (OSError, ConnectionError) as error:
        error_text = str(error) or type(error).__name__
    finally:
        for signum, handler in previous_handlers.items():
            signal.signal(signum, handler)
        if started:
            try:
                profile_request(host, port, features, mem, address, 2)
            except (OSError, ConnectionError):
                pass
        mem.close()
    if error_text is not None:
        fail(f"{debugger_name(host, port)}: {error_text}")
    if arguments.json_lines:
        print(json.dumps({"type": "end"}), flush=True)


# --- What-if switches (xodk profile whatif): change how draws are sent and measure the GPU time that moves

def profile_what_if_switches(requested):
    """The switches asked for (ids W1 to W8, names, or aliases; all when none given): dicts of id, name, mask, does, meaning."""
    if not requested:
        return [{"id": identifier, "name": name, "mask": mask, "does": does, "meaning": meaning}
                for identifier, name, mask, does, meaning in WHAT_IF_SWITCHES]
    chosen, seen = [], set()
    for word in requested:
        key = word.strip().lower().replace("_", "-")
        if key in ("all", "*"):
            indexes = range(len(WHAT_IF_SWITCHES))
        elif key in WHAT_IF_ALIASES:
            indexes = (WHAT_IF_ALIASES[key],)
        else:
            fail(f"unknown what-if switch {word!r}: use W1 to W8 or " + ", ".join(name for _, name, _, _, _ in WHAT_IF_SWITCHES))
        for index in indexes:
            if index in seen:
                continue
            seen.add(index)
            identifier, name, mask, does, meaning = WHAT_IF_SWITCHES[index]
            chosen.append({"id": identifier, "name": name, "mask": mask, "does": does, "meaning": meaning})
    return chosen


def profile_what_if_statistics(values):
    """One metric's mean, minimum, maximum and spread (maximum - minimum) over the measured frames."""
    if not values:
        return {"frames": 0, "mean": 0.0, "minimum": 0.0, "maximum": 0.0, "spread": 0.0}
    return {"frames": len(values), "mean": sum(values) / len(values), "minimum": min(values), "maximum": max(values),
            "spread": max(values) - min(values)}


def profile_what_if_measures(records, cycles_per_second):
    """The GPU, CPU and frame times of the measured frames: GPU from the frame summaries (nanoseconds), CPU as the frame
    time minus its waits (swap and GPU waits), frame from one EndFrame to the next."""
    cycles = cycles_per_second or 1
    gpu, cpu, frame = [], [], []
    for record in records:
        frame_ms = record["frameCycles"] * 1000.0 / cycles
        wait_ms = record["waitCycles"] * 1000.0 / cycles
        frame.append(frame_ms)
        cpu.append(max(0.0, frame_ms - wait_ms))
        gpu.append(record["gpuNanoseconds"] / 1e6)
    return {"gpuMs": profile_what_if_statistics(gpu), "cpuMs": profile_what_if_statistics(cpu),
            "frameMs": profile_what_if_statistics(frame)}


def profile_what_if_compare(baseline, switched):
    """The deltas (switch minus baseline), whether each is larger than the baseline's spread, and the GPU conclusion; a
    change no larger than the baseline's spread draws no conclusion and says why."""
    metrics = ("gpuMs", "cpuMs", "frameMs")
    delta = {metric: switched[metric]["mean"] - baseline[metric]["mean"] for metric in metrics}
    conclusive = {metric: abs(delta[metric]) > baseline[metric]["spread"] for metric in metrics}
    gpu_measured = baseline["gpuMs"]["maximum"] > 0.0 or switched["gpuMs"]["maximum"] > 0.0
    if not gpu_measured:
        conclusion = None
        reason = "GPU time unavailable (timer queries give 0)"
    elif not conclusive["gpuMs"]:
        conclusion = None
        reason = (f"baseline spread {baseline['gpuMs']['spread']:.2f} ms is not smaller than the change "
                  f"{abs(delta['gpuMs']):.2f} ms")
    else:
        conclusion = (f"saves {abs(delta['gpuMs']):.2f} ms GPU" if delta["gpuMs"] < 0
                      else f"costs {abs(delta['gpuMs']):.2f} ms GPU")
        reason = None
    return {"delta": delta, "conclusive": conclusive, "conclusion": conclusion, "reason": reason}


def profile_what_if_text(stat):
    return f"{stat['mean']:.2f}±{stat['spread']:.2f}"


def profile_what_if_table(result):
    """The what-if table as text lines: each switch against its baseline with the GPU, CPU and frame times and spread."""
    site = result.get("site") or {}
    where = site.get("label") or "every draw"
    if site.get("address"):
        where += f" (0x{site['address']:08x})"
    lines = [f"what-if: {result['frames']} frames a measurement, {where}"]
    headers = ["switch", "GPU ms baseline -> switch", "Δ GPU", "CPU ms baseline -> switch", "frame ms baseline -> switch", "conclusion"]
    rows = []
    for sw in result["switches"]:
        base, after = sw["baseline"], sw["switched"]
        change = sw["delta"]["gpuMs"]
        delta = f"{change:+.2f}" if abs(change) >= 0.005 else "0.00"
        conclusion = sw["conclusion"] or f"no conclusion: {sw['reason']}"
        rows.append([f"{sw['id']} {sw['name']}", f"{profile_what_if_text(base['gpuMs'])} -> {profile_what_if_text(after['gpuMs'])}",
                     delta, f"{profile_what_if_text(base['cpuMs'])} -> {profile_what_if_text(after['cpuMs'])}",
                     f"{profile_what_if_text(base['frameMs'])} -> {profile_what_if_text(after['frameMs'])}", conclusion])
    widths = [max(len(headers[column]), *(len(row[column]) for row in rows)) for column in range(len(headers))]
    lines.append("  ".join(header.ljust(widths[column]) for column, header in enumerate(headers)).rstrip())
    for row in rows:
        lines.append("  ".join(cell.ljust(widths[column]) for column, cell in enumerate(row)).rstrip())
    return lines


def profile_write_words(host, port, features, mem, address, values):
    """Writes the recorder state block's 32-bit words (offset, value pairs) without a request: through OXOS-MEMW when
    the debugger has mem=2 (nothing stops), else through gdb (the console stops for the write)."""
    if mem is not None and features.supports("mem", 2):
        for offset, value in values:
            mem.write(address + offset, value & 0xFFFFFFFF)
        return

    def write(debugger):
        for offset, value in values:
            write_memory(debugger, address + offset, struct.pack("<I", value & 0xFFFFFFFF))

    profile_session(host, port, write)


def profile_write_what_if(host, port, features, mem, address, mask, site):
    """Writes the what-if words: the call site first when a switch goes on, the mask first when it is cleared, so the
    title never sees a new mask with a stale call site."""
    if mask != 0:
        values = [(PROFILE_WHAT_IF_SITE_OFFSET, site), (PROFILE_WHAT_IF_OFFSET, mask)]
    else:
        values = [(PROFILE_WHAT_IF_OFFSET, 0), (PROFILE_WHAT_IF_SITE_OFFSET, site)]
    profile_write_words(host, port, features, mem, address, values)


def profile_wait_what_if_applied(mem, address, mask, site, previous_active, timeout=5.0):
    """Waits until whatIfActive shows the request was applied (a new frame number, and the words hold the request) and
    10 more frames ended; returns (whatIfActive, state)."""
    deadline = time.monotonic() + timeout
    settled = None
    state = None
    while time.monotonic() < deadline:
        try:
            state = read_profile_state(mem.read, address)
        except ConnectionError as error:
            fail(f"{error}")
        if state["recording"] and state["whatIf"] == mask and state["whatIfSite"] == site:
            active = state["whatIfActive"]
            if active != 0 and active != previous_active:
                settled = active
            if settled is not None and active == settled and state["frames"] >= settled + 10:
                return settled, state
        time.sleep(0.01)
    fail(f"whatIfActive did not show whatIf 0x{mask:x} at site 0x{site:x} within {timeout:g} s")


def profile_what_if_measure_frames(mem, address, count, timeout):
    """The frame summary records of the next count frames ended after now (plus enough frames after them for their GPU
    times to arrive): count records, the state read with them."""
    cycles = 0
    try:
        state = read_profile_state(mem.read, address)
    except ConnectionError as error:
        fail(f"{error}")
    start = state["frames"]
    deadline = time.monotonic() + timeout
    while state["frames"] < start + count + 5:
        if time.monotonic() > deadline:
            fail(f"the title ended only {state['frames'] - start} of the {count + 5} frames measured within {timeout:g} s")
        time.sleep(0.01)
        try:
            state = read_profile_state(mem.read, address)
        except ConnectionError as error:
            fail(f"{error}")
    cycles = state["cyclesPerSecond"]
    if not cycles:
        fail("the recorder has no processor clock yet: the title did not end a frame through XODK")
    try:
        records = profile_frame_summaries(mem, state, first=start)
    except ConnectionError as error:
        fail(f"{error}")
    by_frame = {record["frame"]: record for record in records}
    chosen = []
    for number in range(start + 1, start + count + 1):
        record = by_frame.get(number)
        if record is None:
            fail(f"the frame summary ring lost frame {number}: ask for fewer frames")
        chosen.append(record)
    return chosen, state


# The GL entry points that make draws and carry a call site (DrawCallSite in the OpenGL engine).
WHAT_IF_DRAW_ENTRY_POINTS = {
    "glBegin", "glCallList", "glCallLists", "glDrawArrays", "glDrawArraysEXT", "glDrawElements", "glDrawRangeElements",
    "glDrawRangeElementsEXT", "glMultiDrawArrays", "glMultiDrawArraysEXT", "glMultiDrawElements", "glMultiDrawElementsEXT",
}


def profile_site_files_match(name, requested):
    name = name.replace("\\", "/")
    requested = requested.replace("\\", "/")
    while name.startswith("./"):
        name = name[2:]
    if name == requested:
        return True
    if "/" not in requested:
        return name.rsplit("/", 1)[-1] == requested
    return requested.endswith("/" + name) or name.endswith("/" + requested)


def profile_site_address(symbols, site_text):
    """Resolves --site FILE:LINE to the call site address a draw records (the return address after its call to a GL
    draw entry point): FILE:LINE from main.exe's line table, then the call instructions on that line. Returns the
    address and the label FILE:LINE."""
    file_text, separator, line_text = site_text.rpartition(":")
    if not separator or not file_text or not line_text.isdigit() or int(line_text) <= 0:
        fail(f"--site wants FILE:LINE, not {site_text!r}")
    line_wanted = int(line_text)
    clang = find_llvm_21()
    if clang is None:
        fail("LLVM 21 is needed to resolve --site (xodk doctor says how)")
    tools = clang.parent
    symbols_path = pathlib.Path(symbols)
    try:
        lines_output = subprocess.run([str(tools / "llvm-dwarfdump"), "--debug-line", str(symbols_path)], capture_output=True, text=True,
                                      timeout=180).stdout
        nm_output = subprocess.run([str(tools / "llvm-nm"), "-n", "--defined-only", str(symbols_path)], capture_output=True, text=True,
                                   timeout=60).stdout
    except (OSError, subprocess.TimeoutExpired) as error:
        fail(f"could not read {symbols}: {error}")
    draw_addresses = set()
    for output_line in nm_output.splitlines():
        parts = output_line.split()
        if len(parts) == 3 and parts[1] in "tT":
            name = parts[2][1:] if parts[2].startswith("_") else parts[2]
            name = re.sub(r"@\d+$", "", name)
            if name in WHAT_IF_DRAW_ENTRY_POINTS:
                draw_addresses.add(int(parts[0], 16))
    # The line table's rows, per compile unit (file names are numbered per unit).
    file_names, pending_file, rows, all_rows = {}, None, [], []

    def flush():
        if rows:
            all_rows.extend(rows)
        rows.clear()

    for raw in lines_output.splitlines():
        stripped = raw.strip()
        if stripped.startswith("debug_line["):
            flush()
            file_names, pending_file = {}, None
            continue
        header = re.match(r"file_names\[\s*(\d+)\]:", stripped)
        if header:
            pending_file = int(header.group(1))
            continue
        if pending_file is not None:
            named = re.match(r'name:\s*"(.*)"', stripped)
            if named:
                file_names[pending_file] = named.group(1)
                pending_file = None
            continue
        row = re.match(r"^0x([0-9a-fA-F]+)\s+(\d+)\s+\d+\s+(\d+)(.*)$", stripped)
        if row:
            rows.append((int(row.group(1), 16), int(row.group(2)), file_names.get(int(row.group(3))), "end_sequence" in row.group(4)))
    flush()
    ranges = []
    for index, (address, line_number, file_name, end_sequence) in enumerate(all_rows):
        if end_sequence or line_number != line_wanted or file_name is None or not profile_site_files_match(file_name, file_text):
            continue
        if index + 1 >= len(all_rows):
            continue
        end = all_rows[index + 1][0]
        if end > address:
            ranges.append((address, end))
    if not ranges:
        fail(f"{site_text} has no code in {symbols_path}'s line table (build the title with debug line info and check the file and line)")
    sites = set()
    for start, end in sorted(set(ranges)):
        try:
            disassembly = subprocess.run([str(tools / "llvm-objdump"), "-d", f"--start-address=0x{start:x}", f"--stop-address=0x{end + 16:x}",
                                          str(symbols_path)], capture_output=True, text=True, timeout=60).stdout
        except (OSError, subprocess.TimeoutExpired) as error:
            fail(f"llvm-objdump could not read {symbols}: {error}")
        instructions = []
        for output_line in disassembly.splitlines():
            instruction = re.match(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2}\s+)+)\s*([a-z][a-z0-9.]*)(?:\s+(.*))?$", output_line)
            if instruction:
                instructions.append((int(instruction.group(1), 16), len(instruction.group(2).split()), instruction.group(3), instruction.group(4) or ""))
        for index, (address, size, mnemonic, operands) in enumerate(instructions):
            if address < start or address >= end or not mnemonic.startswith("call"):
                continue
            target = re.search(r"0x([0-9a-f]+)", operands)
            hit = target is not None and int(target.group(1), 16) in draw_addresses
            if not hit:
                named = re.search(r"<([^>]+)>", operands)
                if named:
                    name = named.group(1).lstrip("_")
                    hit = re.sub(r"@\d+$", "", name) in WHAT_IF_DRAW_ENTRY_POINTS
            if hit:
                return_address = instructions[index + 1][0] if index + 1 < len(instructions) else address + size
                sites.add(return_address)
    if not sites:
        fail(f"{site_text} has no call to a GL draw entry point (glDrawElements, glDrawArrays, glBegin, glCallList, ...)")
    if len(sites) > 1:
        fail(f"{site_text} has {len(sites)} draw calls ({', '.join(f'0x{site:08x}' for site in sorted(sites))}); put each draw on its own line")
    return next(iter(sites)), f"{file_text}:{line_wanted}"


def profile_what_if(arguments):
    """Runs the what-if switches one at a time on the running title: baseline frames, the switch, wait for the engine
    to apply it (whatIfActive) and 10 frames, switched frames, restore. Prints the table or JSON."""
    requested = list(arguments.switches)
    console = arguments.debugger
    if console and not requested and (console.lower() in WHAT_IF_ALIASES or console.lower() in ("all", "*")):
        requested.insert(0, console)
        console = None
    console = console or console_setting("XODK_CONSOLE") or fail("name the debugger, HOST[:PORT]")
    host, port = host_and_port(console, DEBUGGER_PORT)
    symbols = pathlib.Path(arguments.symbols or "build/bin/main.exe")
    if not symbols.is_file():
        fail(f"no {symbols}: give the running title's main.exe with --symbols (build/bin/main.exe in its folder)")
    frames = arguments.frames
    if frames < 1:
        fail("--frames wants at least 1 frame")
    switches = profile_what_if_switches(requested)
    site, site_label = 0, "every draw"
    if arguments.site:
        site, site_label = profile_site_address(symbols, arguments.site)
    address = profile_symbol_address(symbols)
    features = debugger_features(host, port)
    missing = features.missing("mem", 1, "the what-if switches", debugger_name(host, port))
    if missing:
        fail(missing)
    udp = debugger_udp_address(host, port)
    if udp is None:
        fail(f"{host} does not resolve")
    mem = DebuggerMemory(*udp)
    started = False
    what_if_touched = False
    timeout = max(4.0, frames * 0.1 + 4.0)
    try:
        try:
            state = read_profile_state(mem.read, address)
        except ConnectionError as error:
            fail(f"{debugger_name(host, port)}: {error}")
        if state["version"] < 11:
            fail(f"the title's profiler state block is version {state['version']}: the what-if switches need version 11 (rebuild the title with this XODK)")
        if not state["recording"]:
            started = True
            try:
                ring = profile_start_recording(host, port, features, mem, address, [(PROFILE_REQUESTED_OPTIONS_OFFSET, 0)], wait=5.0)
                state = read_profile_state(mem.read, address)
            except ConnectionError as error:
                fail(f"{debugger_name(host, port)}: {error}")
            if ring is None:
                fail("the title did not start recording: it ends no frames through XODK or xodk::profile::EndFrame")
        # Prime the engine's own GPU frame timing: a site change with no switch active leaves every draw as it is.
        previous_active = state["whatIfActive"]
        prime_site = 1 if state["whatIfSite"] != 1 else 2
        what_if_touched = True
        profile_write_what_if(host, port, features, mem, address, 0, prime_site)
        active, _ = profile_wait_what_if_applied(mem, address, 0, prime_site, previous_active)
        profile_write_what_if(host, port, features, mem, address, 0, 0)
        active, _ = profile_wait_what_if_applied(mem, address, 0, 0, active)
        results = []
        for sw in switches:
            if not arguments.json:
                print(f"xodk: what-if {sw['id']} {sw['name']}: baseline {frames} frames...", file=sys.stderr, flush=True)
            baseline_records, baseline_state = profile_what_if_measure_frames(mem, address, frames, timeout)
            baseline = profile_what_if_measures(baseline_records, baseline_state["cyclesPerSecond"])
            profile_write_what_if(host, port, features, mem, address, sw["mask"], site)
            active, _ = profile_wait_what_if_applied(mem, address, sw["mask"], site, active)
            if not arguments.json:
                print(f"xodk: what-if {sw['id']} {sw['name']}: switch on, {frames} frames...", file=sys.stderr, flush=True)
            switched_records, switched_state = profile_what_if_measure_frames(mem, address, frames, timeout)
            switched = profile_what_if_measures(switched_records, switched_state["cyclesPerSecond"])
            profile_write_what_if(host, port, features, mem, address, 0, 0)
            active, _ = profile_wait_what_if_applied(mem, address, 0, 0, active)
            comparison = profile_what_if_compare(baseline, switched)
            results.append({"id": sw["id"], "name": sw["name"], "mask": sw["mask"], "does": sw["does"], "meaning": sw["meaning"],
                            "baseline": baseline, "switched": switched, **comparison})
        result = {"frames": frames, "site": {"address": site, "label": site_label, "text": arguments.site or None}, "switches": results,
                  "gpuAvailable": any(entry["baseline"]["gpuMs"]["maximum"] > 0.0 for entry in results)}
        if arguments.json:
            print(json.dumps(result))
        else:
            for line in profile_what_if_table(result):
                print(line)
    finally:
        # Leave the title drawing normally, and stop a recording this command started.
        if what_if_touched:
            try:
                profile_write_what_if(host, port, features, mem, address, 0, 0)
            except (OSError, ConnectionError, SystemExit):
                pass
        if started:
            try:
                profile_request(host, port, features, mem, address, 2)
            except (OSError, ConnectionError, SystemExit):
                pass
        mem.close()


def profile_short_name(name):
    """A function's name without the parameters of the functions around it (a lambda's: DrawString(...)::$_1::operator())."""
    name = name.replace("(anonymous namespace)", "\0")
    while True:
        shorter = re.sub(r"\([^()]*\)(?=::)", "", name)
        if shorter == name:
            return name.replace("\0", "(anonymous namespace)")
        name = shorter


def profile_site_label(described):
    """Where a cost comes from, from a code address's functions (TitleCode.describe, innermost first): the innermost in
    the title's own code, else the innermost outside the C and C++ libraries, as "function (file:line)"."""
    chosen = next((entry for entry in described if entry[2] == TitleCode.OWN), None) or next(
        (entry for entry in described if entry[2] == TitleCode.OTHER), None) or described[0]
    return f"{chosen[0]} ({chosen[1]})" if chosen[1] else chosen[0]


def profile_event_value(event):
    """An event's value as the capture file keeps it: a draw's four packed parts as a list of four numbers (the packed
    64 bits are more than a JSON reader's double holds exactly), any other value as it is."""
    if PROFILE_EVENT_TYPES.get(event["type"]) in ("draw_parts", "resource_shape", "draw_setup"):
        return [(event["value"] >> shift) & 0xFFFF for shift in (0, 16, 32, 48)]
    if event["type"] == PROFILE_DRAW_GPU:
        # The draw's sequence number, the GPU's nanoseconds for it, the pixels it wrote.
        return [event["name"], event["value"] & 0xFFFFFFFF, (event["value"] >> 32) & 0xFFFFFFFF]
    if event["type"] in (PROFILE_PIPELINE_COMBINERS, PROFILE_DRAW_SAMPLING, PROFILE_TARGET, PROFILE_DRAW_GEOMETRY):
        # A 64-bit packed record: low 32 bits, high 32 bits.
        value = event["value"] & 0xFFFFFFFFFFFFFFFF
        return [value & 0xFFFFFFFF, value >> 32]
    if PROFILE_EVENT_TYPES.get(event["type"]) == "draw_picture":
        # The draw's sequence number, its picture's index, 1 when the picture's rows run bottom to top.
        return [event["name"], event["value"] & 0xFFFFFFFF, (event["value"] >> 32) & 1]
    if event["type"] == PROFILE_LOG_EVENT:
        # The text's position in the debug output ring and its length.
        value = event["value"] & 0xFFFFFFFFFFFFFFFF
        return [value & 0xFFFFFFFF, value >> 32]
    if event["type"] in (PROFILE_FRAME_COUNTERS, PROFILE_SCOPE_COUNTERS):
        # Counter 0's delta (low 32 bits) and counter 1's (high 32 bits).
        value = event["value"] & 0xFFFFFFFFFFFFFFFF
        return [value & 0xFFFFFFFF, value >> 32]
    return event["value"]


def profile_log_entry(data, size, written, position, length):
    """A LOG event's text from the debug output ring's bytes, or "" when the ring has overwritten the line."""
    if not data or not size or length == 0 or position < max(0, written - size) or position + length > written:
        return ""
    raw = bytes(data[(position + offset) % size] for offset in range(length))
    return raw.decode(errors="replace")


def decode_profile_ring(state, ring):
    """The ring's events in the order they were written: each slot checked against its sequence (an event being written
    when the title stopped, or left from before Start, is dropped)."""
    written, capacity = state["written"], state["capacity"]
    first = max(0, written - capacity)
    events = []
    for index in range(first, written):
        time_, sequence, thread, name, kind, check, extra, value = PROFILE_EVENT.unpack_from(ring, (index % capacity) * PROFILE_EVENT.size)
        if sequence != index + 1 or check != sequence & 0xFF:
            continue
        events.append({"sequence": sequence, "time": time_, "thread": thread, "name": name, "type": kind, "extra": extra, "value": value})
    return events


def profile_thread_names(capture):
    """The names the title gave its threads with profile::NameThread, as {thread object address: name}."""
    names = {}
    for entry in capture.get("threads") or []:
        if isinstance(entry, list) and len(entry) >= 2 and isinstance(entry[0], int):
            names[entry[0]] = str(entry[1])
    return names


PROFILE_FRAME_BUDGET_EVENT = 29


def profile_budget(events, video=""):
    """The frame budget in milliseconds and where it came from: the title's own (the latest FRAME_BUDGET event,
    profile::SetFrameBudget, in microseconds; 0 there means the display's), else the display's period from the START
    event's refresh rate (millihertz in its extra), else the console's video mode (576i is 50 Hz, every other mode 60),
    else 16.7 ms, assumed."""
    title_budget = None
    refresh = 0
    for event in events:
        if event[3] == 1 and not refresh:
            refresh = event[6] or 0
        elif event[3] == PROFILE_FRAME_BUDGET_EVENT and isinstance(event[5], (int, float)):
            title_budget = event[5] if event[5] > 0 else None
    if title_budget:
        return round(title_budget / 1000.0, 2), "set by the title"
    if refresh:
        return round(1000.0 / (refresh / 1000.0), 1), f"the display's {refresh / 1000.0:g} Hz"
    if video:
        hertz = 50 if video.startswith("576i") else 60
        return (20.0 if hertz == 50 else 16.7), f"the {video.split()[0]} video mode's {hertz} Hz"
    return 16.7, "assumed: the capture holds no refresh rate"


def profile_default_budget_ms(events, video=""):
    """The frame budget in milliseconds (profile_budget without where it came from)."""
    return profile_budget(events, video)[0]


def profile_parse_budget(text):
    """--budget: the frame budget as milliseconds (33.3 or 33.3ms) or as a frame rate (30fps, 50hz): 1000 / rate."""
    match = re.match(r"^\s*(\d+(?:\.\d+)?)\s*(ms|fps|hz)?\s*$", str(text), re.I)
    if not match or float(match.group(1)) <= 0:
        raise argparse.ArgumentTypeError(f"{text!r}: give milliseconds (33.3 or 33.3ms) or a frame rate (30fps, 50hz)")
    value = float(match.group(1))
    if (match.group(2) or "ms").lower() in ("fps", "hz"):
        return round(1000.0 / value, 2)
    return value


PROFILE_REPORT_VERSION = 1


def profile_events_apart_ms(capture):
    """How far apart (ms) the title's events are from the debugger's CPU samples and thread switches, which share the
    events' clock: 0 when they overlap, None when the capture has no samples or switches. A title that could not start
    recording leaves its last recording in the ring, and a capture that read it holds events from another time."""
    events = capture.get("events") or []
    times = [event[1] for event in events if isinstance(event[1], (int, float))]
    others = [sample[0] for sample in (capture.get("cpuSamples") or {}).get("samples") or []]
    others += [switch[0] for switch in capture.get("switches") or []]
    cycles = (capture.get("cyclesPerSecond") or 0) / 1000
    if not times or not others or cycles <= 0:
        return None
    gap = max(min(others) - max(times), min(times) - max(others), 0)
    return gap / cycles


def profile_finding(rule_id, summary, cost=0.0, evidence=(), where=(), severity=None, confidence=None, **extra):
    """One finding from the rules table: the rule's severity, fixes, learn and sample links, plus this report's
    summary, measured cost (ms a frame), evidence (metric, value, threshold), where and captureMore."""
    rule = PROFILE_FINDING_RULES[rule_id]
    item = {"id": rule_id, "category": rule["category"], "severity": severity or rule["severity"],
            "costMsPerFrame": round(float(max(0.0, cost)), 3), "summary": summary, "evidence": list(evidence),
            "where": [place for place in where if place], "fix": list(rule["fix"]), "learn": rule["learn"],
            "confidence": confidence or rule["confidence"]}
    if rule["sample"]:
        item["sample"] = rule["sample"]
    item.update(extra)
    return item


def profile_report_capture_options(capture, report):
    """What the capture recorded with, for the report header: the capture's options, or inferred from the data."""
    options = capture.get("captureOptions") or {}
    names = []
    if options.get("draws") or report["draws"].get("count"):
        names.append("draws")
    hz = options.get("samples") or (capture.get("cpuSamples") or {}).get("hz") or 0
    if hz:
        names.append(f"samples {hz:g} Hz")
    elif (capture.get("cpuSamples") or {}).get("samples"):
        names.append("samples")
    if options.get("frame") or report.get("capturedFrame", {}).get("draws"):
        names.append("frame")
    if options.get("pictures") or report.get("pictures", {}).get("count"):
        names.append("pictures")
    if options.get("allocations") or (capture.get("allocations") or {}).get("outstanding"):
        names.append("allocations")
    if options.get("counters") or (report.get("cpu") or {}).get("counters"):
        names.append("counters")
    if options.get("triggerFrameMs"):
        names.append(f"hitch trigger {options['triggerFrameMs']} ms")
    if options.get("stream"):
        names.append("stream")
    return names


def profile_diagnose(capture, report, raw_draws=None, count_series=None, cycles=None, file_calls=None):
    """The verdict, capture quality and findings for one capture: every rule reads the report and the rules table, returns
    (verdict, quality, findings); capture-quality findings come first, then performance findings ranked by cost."""
    raw_draws = raw_draws or []
    count_series = count_series or {}
    cycles = cycles or (capture.get("cyclesPerSecond", 1000.0) / 1000.0) or 1.0
    frames = report["frames"]
    count = max(frames.get("count", 0), 1)
    budget = float(frames.get("budgetMs") or 0.0)
    average = float(frames.get("averageMilliseconds") or 0.0)
    longest = float(frames.get("longestMilliseconds") or 0.0)
    over_budget = int(frames.get("overBudget") or 0)
    # A frame measured draw by draw is paced by the profiler, not the title, and is not counted against the budget.
    counted = int(frames.get("counted", frames.get("count", 0)) or 0)
    measured_count = len(frames.get("measured") or [])
    measured_note = ""
    if measured_count:
        measured_note = (f" Not counted: {measured_count} frame{'s' if measured_count != 1 else ''} the profiler measured "
                         f"draw by draw.")
    console = str(report.get("console") or capture.get("console") or "")
    xemu = bool(capture.get("isXemu")) or "xemu" in console.lower()
    timings_ok = not xemu and frames.get("count", 0) > 0
    max_frames = max(frames.get("count", 0), 1)

    def rule(rule_id):
        return PROFILE_FINDING_RULES[rule_id]["thresholds"]

    quality_findings = []
    problems = []
    lost = int(report.get("overwritten") or 0)
    gaps = report.get("gaps") or []
    if lost > 0 or gaps:
        problems.append(f"{lost} events lost to ring overflow" if lost else "events could not be fetched")
        overwritten = lost + sum(int(last) - int(first) + 1 for first, last in gaps)
        quality_findings.append(profile_finding(
            "ring_overflowed", f"{overwritten} events were lost to ring overflow; the capture is incomplete",
            evidence=[{"metric": "overwritten", "value": overwritten, "threshold": rule("ring_overflowed")["minLost"]}],
            confidence="measured", captureMore="bin/xodk profile capture --for hitch --stream"))
    apart = profile_events_apart_ms(capture)
    if apart is not None and apart > rule("events_out_of_time")["minApartMs"]:
        problems.append("the events and the CPU samples or thread switches come from different times")
        quality_findings.append(profile_finding(
            "events_out_of_time", f"the title's events and the debugger's CPU samples or thread switches are {apart / 1000:.2f} s apart: "
            "the events are from another recording, and the GPU lane, CPU rows and samples do not line up with them",
            evidence=[{"metric": "apartMs", "value": round(apart, 1), "threshold": rule("events_out_of_time")["minApartMs"]}],
            confidence="measured", captureMore="bin/xodk profile capture --for quick"))
    cpu = report.get("cpu") or {}
    samples_block = capture.get("cpuSamples") or {}
    stack_cut = samples_block.get("stackCut")
    stack_samples = len(samples_block.get("samples") or [])
    cut_share = (stack_cut / stack_samples) if stack_cut is not None and stack_samples else 0.0
    if cut_share > rule("stacks_truncated")["minCutShare"]:
        problems.append(f"{cut_share * 100:.0f}% of stacks cut short")
        quality_findings.append(profile_finding(
            "stacks_truncated", f"{cut_share * 100:.0f}% of CPU stacks stopped before the outermost function",
            evidence=[{"metric": "cpuSamples.stackCutShare", "value": round(cut_share, 3),
                       "threshold": rule("stacks_truncated")["minCutShare"]}], confidence="measured"))
    if xemu:
        problems.append("timings from xemu are the host PC's")
        quality_findings.append(profile_finding(
            "timings_from_xemu", "xemu timings are the host PC's: only counts, bytes, pixels and static facts are valid",
            confidence="xemu"))
    options = capture.get("captureOptions") or {}
    if options.get("samples") and cpu.get("samples", 0) > 0 and not capture.get("codeFrames"):
        problems.append("symbols do not match the build")
        quality_findings.append(profile_finding(
            "symbols_mismatch", "CPU stacks could not be named: the symbols do not match the running build",
            confidence="measured"))
    omitted = capture.get("omittedFeatures") or []
    if omitted:
        problems.append("optional data left out")
        quality_findings.append(profile_finding(
            "feature_missing", "Optional data left out: " + "; ".join(omitted),
            evidence=[{"metric": "omittedFeatures", "value": len(omitted), "threshold": 1}], confidence="measured"))
    if not problems:
        trust_level = "good"
        trust_text = "good (no events lost, no stacks cut short)"
    elif xemu and len(problems) <= 2 and not (lost or gaps or cut_share > rule("stacks_truncated")["minCutShare"]):
        trust_level = "counts"
        trust_text = "counts and static facts only: xemu timings are the host PC's"
    else:
        trust_level = "reduced"
        trust_text = "reduced (" + ", ".join(problems) + ")"

    findings = []

    def add(rule_id, summary, cost=0.0, evidence=(), where=(), **extra):
        findings.append(profile_finding(rule_id, summary, cost, evidence, where, **extra))

    # --- Frame and bottleneck
    waits = report.get("waits") or {}

    def wait_per_frame(name):
        entry = waits.get(name)
        if not entry:
            return 0.0, 0.0
        return entry["calls"] / count, entry["milliseconds"] / count

    if timings_ok:
        if over_budget >= rule("over_budget")["minOverBudgetFrames"]:
            add("over_budget", f"{over_budget} of {counted} frames are over the {budget:g} ms budget",
                evidence=[{"metric": "frames.overBudget", "value": over_budget, "threshold": rule("over_budget")["minOverBudgetFrames"]},
                          {"metric": "frames.averageMilliseconds", "value": round(average, 2), "threshold": budget}])
        if (counted >= 4 and budget > 0 and longest > budget * rule("hitches")["minLongestOverBudgetRatio"]
                and longest - budget >= rule("hitches")["minLongestOverBudgetMs"]
                and over_budget <= counted * rule("hitches")["maxOverBudgetShare"]):
            slowest = (frames.get("slowest") or [{}])[0]
            hitch_extra = {} if (capture.get("captureOptions") or {}).get("preset") == "hitch" else {
                "captureMore": "bin/xodk profile capture --for hitch"}
            add("hitches", f"An isolated slow frame took {longest:.1f} ms against the {budget:g} ms budget",
                cost=max(0.0, longest - budget) / count,
                evidence=[{"metric": "frames.longestMilliseconds", "value": round(longest, 2),
                           "threshold": round(budget * rule("hitches")["minLongestOverBudgetRatio"], 2)}],
                where=[f"frame {slowest.get('frame', '?')} at {slowest.get('at', 0) / 1000:.2f} s"], **hitch_extra)
        if over_budget == 0 and counted >= 4 and budget > 0 and average <= budget * rule("headroom")["maxAverageBudgetRatio"]:
            add("headroom", f"Headroom: {average:.1f} ms a frame against a {budget:g} ms budget")
        # Bottleneck findings. A span that owns the frame is CPU work, whatever the GPU query reports around it.
        swap_wait = wait_per_frame("swap")[1]
        gpu = report.get("gpu") or {}
        gpu_available = bool(gpu.get("frames"))
        gpu_average = gpu.get("averageMilliseconds", 0.0) if gpu_available else 0.0
        span_rows = sorted((report.get("spans") or {}).items(), key=lambda item: -item[1].get("selfMilliseconds", 0.0))
        cpu_dominates = False
        if span_rows and average > 0:
            self_frame = span_rows[0][1].get("selfMilliseconds", 0.0) / count
            cpu_dominates = self_frame >= rule("span_dominates")["minSelfMsPerFrame"] and self_frame / average >= rule("span_dominates")["minShare"]
        push_wait_ms = wait_per_frame("push buffer room")[1] + wait_per_frame("staging room")[1]
        gpu_waits = push_wait_ms >= rule("push_buffer_waits")["minMsPerFrame"]
        if over_budget > 0 and average > budget * 1.02:
            if gpu_waits or (not cpu_dominates and ((gpu_available and gpu_average >= average * rule("gpu_bound")["minGpuShare"])
                                                   or swap_wait >= average * rule("gpu_bound")["minSwapWaitShare"])):
                extra = {"captureMore": "bin/xodk profile capture --for gpu"} if not (report.get("capturedFrame") or {}).get("draws") else {}
                add("gpu_bound", f"GPU-bound: {gpu_average:.1f} ms of GPU time a frame against {average:.1f} ms a frame"
                    + (f", with {push_wait_ms:.1f} ms of GPU waits" if gpu_waits else ""),
                    evidence=[{"metric": "gpu.averageMilliseconds", "value": round(gpu_average, 2),
                               "threshold": round(average * rule("gpu_bound")["minGpuShare"], 2)}], **extra)
            else:
                extra = {}
                if report["draws"].get("count", 0) == 0 or cpu.get("samples", 0) == 0:
                    extra["captureMore"] = "bin/xodk profile capture --for draws"
                add("cpu_bound", f"CPU-bound: {average:.1f} ms a frame against a {budget:g} ms budget, with the CPU busy",
                    evidence=[{"metric": "waits.swap.msPerFrame", "value": round(swap_wait, 2),
                               "threshold": round(average * rule("cpu_bound")["maxSwapWaitShare"], 2)}], **extra)
        for wait_name, rule_id in (("push buffer room", "push_buffer_waits"), ("staging room", "staging_waits")):
            calls_per_frame, ms_per_frame = wait_per_frame(wait_name)
            thresholds = rule(rule_id)
            if ms_per_frame >= thresholds["minMsPerFrame"] or calls_per_frame >= thresholds["minWaitsPerFrame"]:
                add(rule_id, f"The CPU waits for {wait_name}: {calls_per_frame:.1f} waits and {ms_per_frame:.2f} ms a frame",
                    cost=ms_per_frame,
                    evidence=[{"metric": f"waits.{wait_name}.msPerFrame", "value": round(ms_per_frame, 2),
                               "threshold": thresholds["minMsPerFrame"]}],
                    where=[wait_name])
        # Spans.
        if span_rows:
            top_name, top = span_rows[0]
            self_frame = top.get("selfMilliseconds", 0.0) / count
            share = self_frame / average if average > 0 else 0.0
            if self_frame >= rule("span_dominates")["minSelfMsPerFrame"] and share >= rule("span_dominates")["minShare"]:
                extra = {"captureMore": "bin/xodk profile capture --for cpu"} if cpu.get("samples", 0) == 0 else {}
                add("span_dominates", f"The '{top_name}' span takes {self_frame:.2f} ms a frame of its own ({share * 100:.0f}% of the frame)",
                    cost=self_frame,
                    evidence=[{"metric": "spans[].selfMilliseconds", "value": round(self_frame, 2),
                               "threshold": rule("span_dominates")["minSelfMsPerFrame"]}], where=[top_name], **extra)
        # CPU samples.
        if cpu.get("samples", 0) >= rule("hot_function")["minSamples"]:
            self_rows = [entry for entry in (cpu.get("self") or [])
                         if not entry.get("function", "").startswith(("(kernel", "(deeper"))
                         and "kernel" not in entry.get("function", "").lower()
                         and entry.get("function") != "idle"]
            if self_rows:
                top = self_rows[0]
                share = top.get("share", 0.0)
                if share >= rule("hot_function")["minShare"]:
                    add("hot_function", f"{top.get('function', '?')} is {share * 100:.0f}% of CPU samples ({top.get('samples', 0)} samples)",
                        cost=share * average,
                        evidence=[{"metric": "cpu.self[0].share", "value": round(share, 3), "threshold": rule("hot_function")["minShare"]}],
                        where=[top.get("function", "?")])
            line_rows = [entry for entry in (cpu.get("titleLines") or []) + (cpu.get("hottestLines") or [])
                         if entry.get("line") and not entry.get("line", "").startswith(("(kernel", "(deeper"))
                         and "kernel" not in entry.get("line", "").lower()]
            if line_rows:
                top = max(line_rows, key=lambda entry: entry.get("share", 0.0) + (0.001 if entry in (cpu.get("hottestLines") or []) else 0.0))
                share = top.get("share", 0.0)
                if share >= rule("hot_line")["minShare"]:
                    add("hot_line", f"{top.get('line', '?')} carries {share * 100:.0f}% of the thread's samples",
                        cost=share * average,
                        evidence=[{"metric": "cpu.titleLines[].share", "value": round(share, 3), "threshold": rule("hot_line")["minShare"]}],
                        where=[top.get("line", "?")])
            levels = cpu.get("levels") or {}
            kernel_share = sum(entry.get("share", 0.0) for name, entry in levels.items() if name.startswith("kernel"))
            if kernel_share >= rule("kernel_time")["minShare"]:
                add("kernel_time", f"The kernel runs {kernel_share * 100:.0f}% of sampled time",
                    cost=kernel_share * average,
                    evidence=[{"metric": "cpu.levels.kernelShare", "value": round(kernel_share, 3),
                               "threshold": rule("kernel_time")["minShare"]}], where=["kernel"])
            threads = cpu.get("threads") or {}
            if threads:
                total_thread = sum(threads.values()) or 1
                main_name = next((name for name in threads if "main" in name.lower()), max(threads, key=threads.get))
                others = [(name, number) for name, number in threads.items() if name != main_name]
                if others:
                    worker_name, worker_samples = max(others, key=lambda item: item[1])
                    share = worker_samples / total_thread
                    if share >= rule("worker_thread_load")["minThreadShare"]:
                        add("worker_thread_load", f"Thread {worker_name} has {share * 100:.0f}% of CPU samples ({worker_samples} samples)",
                            cost=share * average,
                            evidence=[{"metric": "cpu.threads", "value": round(share, 3),
                                       "threshold": rule("worker_thread_load")["minThreadShare"]}], where=[worker_name])

    # --- Draw submission and GPU (counts and bytes are valid in xemu too; costs only from console timings).
    draws_summary = report.get("draws") or {}
    if raw_draws:
        per_frame = len(raw_draws) / count
        immediate = [draw for draw in raw_draws if (draw.get("pipeline") or {}).get("vertexSource") == "immediate"]
        immediate_per_frame = len(immediate) / count
        immediate_ms = sum(draw.get("cycles", 0) for draw in immediate) / cycles / count if timings_ok else 0.0
        immediate_share = len(immediate) / len(raw_draws)
        thresholds = rule("immediate_mode_draws")
        if len(immediate) and ((immediate_per_frame >= thresholds["minDrawsPerFrame"] and immediate_share >= thresholds["minShare"])
                               or (timings_ok and immediate_ms >= thresholds["minMsPerFrame"])):
            sites = {}
            for draw in immediate:
                site = draw.get("site") or "(the SDK's own)"
                sites[site] = sites.get(site, 0) + 1
            top_sites = [site for site, _ in sorted(sites.items(), key=lambda item: -item[1])[:3]]
            add("immediate_mode_draws", f"{immediate_per_frame:.0f} draws a frame are submitted vertex by vertex",
                cost=immediate_ms,
                evidence=[{"metric": "draws.byPrimitive", "value": round(immediate_per_frame, 1),
                           "threshold": thresholds["minDrawsPerFrame"]}], where=top_sites)
        groups = {name: share for name, share in (draws_summary.get("groupsSent") or {}).items()
                  if name in ("blend", "texture stages", "transform", "combiners", "lights", "fog")}
        if groups and per_frame >= rule("state_resent_per_draw")["minDrawsPerFrame"]:
            group, share = max(groups.items(), key=lambda item: item[1])
            parts = draws_summary.get("parts") or {}
            state_us = sum(parts.get(name, 0.0) for name in ("other state", "vertex program", "texture stages", "combiners"))
            state_ms = state_us * draws_summary.get("perFrame", 0.0) / 1000.0 if timings_ok else 0.0
            thresholds = rule("state_resent_per_draw")
            if share >= thresholds["minGroupShare"] and (not timings_ok or state_ms >= thresholds["minMsPerFrame"]):
                where = [entry.get("site", "") for entry in (draws_summary.get("bySite") or [])[:3]]
                add("state_resent_per_draw", f"{share * 100:.0f}% of draws resend {group} state",
                    cost=state_ms,
                    evidence=[{"metric": f"draws.groupsSent.{group}", "value": round(share, 3),
                               "threshold": thresholds["minGroupShare"]}], where=where)
        built = (report.get("counters") or {}).get("combiner set-ups built a frame")
        if built:
            built_per_frame = max(built.get("highest", 0), built.get("last", 0))
            thresholds = rule("combiner_setups_built")
            if built_per_frame >= max(thresholds["minBuiltPerFrame"], per_frame * thresholds["minShareOfDraws"]):
                add("combiner_setups_built", f"{built_per_frame} combiner set-ups are built a frame for {per_frame:.0f} draws",
                    evidence=[{"metric": "counters['combiner set-ups built a frame']", "value": built_per_frame,
                               "threshold": thresholds["minBuiltPerFrame"]}], where=["combiner set-ups built a frame"])
        staged_kb = draws_summary.get("stagedKilobytesPerFrame", 0.0)
        staging_ms = ((draws_summary.get("parts") or {}).get("client-array staging", 0.0) * draws_summary.get("perFrame", 0.0) / 1000.0
                      if timings_ok else 0.0)
        thresholds = rule("client_arrays_staged")
        if staged_kb >= thresholds["minKilobytesPerFrame"] or staging_ms >= thresholds["minMsPerFrame"]:
            where = [entry.get("site", "") for entry in (draws_summary.get("bySite") or [])[:3]]
            add("client_arrays_staged", f"{staged_kb:.0f} KB of client arrays are staged every frame",
                cost=staging_ms,
                evidence=[{"metric": "draws.stagedKilobytesPerFrame", "value": round(staged_kb, 1),
                           "threshold": thresholds["minKilobytesPerFrame"]}], where=where)
    captured = report.get("capturedFrame") or {}
    if captured.get("draws", 0) and captured.get("screenPixels", 0):
        screen_pixels = captured["screenPixels"]
        measured = [draw for draw in raw_draws if "gpuNanoseconds" in draw]
        gpu_ms = captured.get("typicalGpuMilliseconds", captured.get("gpuMilliseconds", 0.0)) if timings_ok else 0.0
        thresholds = rule("overdraw")
        if captured.get("overdraw", 0.0) > thresholds["minOverdraw"]:
            sites = [entry.get("site", "") for entry in (captured.get("bySite") or [])[:3]]
            add("overdraw", f"Overdraw {captured['overdraw']:.1f}x: {captured['draws']} draws write {captured['pixels']} pixels for a "
                f"{screen_pixels}-pixel target", cost=gpu_ms,
                evidence=[{"metric": "capturedFrame.overdraw", "value": round(captured["overdraw"], 2), "threshold": thresholds["minOverdraw"]}],
                where=sites)
        full_screen = [draw for draw in measured if draw.get("pixels", 0) >= screen_pixels * rule("full_screen_passes")["pixelShare"]]
        full_gpu_ms = sum(profile_draw_cost_ms(draw) for draw in full_screen) if timings_ok else 0.0
        thresholds = rule("full_screen_passes")
        if len(full_screen) >= thresholds["minFullScreenDraws"] and (not timings_ok or full_gpu_ms >= thresholds["minGpuMs"]):
            sites = sorted({draw.get("site", "") for draw in full_screen if draw.get("site")})[:3]
            add("full_screen_passes", f"{len(full_screen)} full-screen draws fill the target",
                cost=full_gpu_ms,
                evidence=[{"metric": "capturedFrame.fullScreenDraws", "value": len(full_screen),
                           "threshold": thresholds["minFullScreenDraws"]}], where=sites)
        if measured:
            top = max(measured, key=profile_draw_cost_ms)
            top_gpu_ms = profile_draw_cost_ms(top) if timings_ok else 0.0
            top_pixels = top.get("pixels", 0)
            thresholds = rule("costly_draw_few_pixels")
            if top_gpu_ms >= thresholds["minGpuMs"] and top_pixels <= screen_pixels * thresholds["maxPixelsShare"]:
                slowed = (f" ({top['gpuNanoseconds'] / 1e6:.2f} ms in the frame measured draw by draw)"
                          if "typicalGpuNanoseconds" in top else "")
                add("costly_draw_few_pixels", f"A draw of {top_pixels} pixels takes {top_gpu_ms:.2f} ms of GPU time{slowed}",
                    cost=top_gpu_ms,
                    evidence=[{"metric": "capturedFrame.costliest[].gpuMilliseconds", "value": round(top_gpu_ms, 2),
                               "threshold": thresholds["minGpuMs"]}], where=[top.get("site") or ""])

    # --- Memory.
    allocations = report.get("allocations") or {}
    churn = allocations.get("churn") or {}
    free_series = count_series.get("free memory") or []
    heap_series = count_series.get("heap used") or []
    free_drop = free_series[0] - free_series[-1] if len(free_series) >= 2 else 0
    heap_growth = heap_series[-1] - heap_series[0] if len(heap_series) >= 2 else 0
    thresholds = rule("leak")
    if (allocations.get("outstandingBytes", 0) >= thresholds["minOutstandingBytes"]
            or free_drop >= thresholds["minFreeDropBytes"] or heap_growth >= thresholds["minHeapGrowthBytes"]):
        sites = [entry.get("site", "") for entry in (allocations.get("bySite") or [])[:3]]
        summary = (f"{allocations.get('outstandingBytes', 0) / 1024:.0f} KB in {allocations.get('outstanding', 0)} blocks is still allocated at the end"
                   if sites else f"Free memory falls by {free_drop / 1024:.0f} KB over the capture")
        extra = {}
        if not sites and free_drop >= thresholds["minFreeDropBytes"]:
            extra["captureMore"] = "bin/xodk profile capture --for memory"
        add("leak", summary, where=sites or ["heap"],
            evidence=[{"metric": "allocations.outstandingBytes", "value": allocations.get("outstandingBytes", 0),
                       "threshold": thresholds["minOutstandingBytes"]}], **extra)
    if churn:
        thresholds = rule("allocation_churn")
        per = churn.get("perFrame") or {}
        if per.get("allocations", 0) >= thresholds["minAllocationsPerFrame"] or per.get("bytesAllocated", 0) >= thresholds["minBytesPerFrame"]:
            sites = [entry.get("site", "") for entry in (churn.get("bySite") or [])[:3]]
            extra = {} if sites else {"captureMore": "bin/xodk profile capture --for memory"}
            add("allocation_churn", f"{per.get('allocations', 0):.0f} allocations and {per.get('bytesAllocated', 0) / 1024:.0f} KB allocated a frame",
                where=sites or ["heap"],
                evidence=[{"metric": "allocations.churn.perFrame.allocations", "value": round(per.get("allocations", 0), 1),
                           "threshold": thresholds["minAllocationsPerFrame"]}], **extra)
    memory_map = report.get("memoryMap")
    if memory_map:
        thresholds = rule("fragmentation")
        for table in ("heap", "gpu"):
            frag = (memory_map.get("fragmentation") or {}).get(table) or {}
            free_bytes = memory_map.get("heapFreeBytes" if table == "heap" else "gpuHeapReservedBytes") or 0
            if table == "gpu":
                free_bytes = memory_map.get("gpuHeapReservedBytes", 0) - memory_map.get("gpuHeapUsedBytes", 0)
            largest = frag.get("largestBytes", 0)
            free_blocks = frag.get("freeBlocks", 0)
            if free_bytes >= thresholds["minFreeBytes"] and free_blocks >= thresholds["minFreeBlocks"] and largest < free_bytes * thresholds["maxLargestShare"]:
                add("fragmentation", f"{table.upper()} heap is fragmented: {free_bytes / 1024:.0f} KB free in {free_blocks} blocks, largest {largest / 1024:.0f} KB",
                    evidence=[{"metric": f"memoryMap.fragmentation.{table}.largestBytes", "value": largest,
                               "threshold": int(free_bytes * thresholds["maxLargestShare"])}], where=[f"{table} heap"])
                break
    resources = (report.get("resources") or {}).get("largest") or []
    thresholds = rule("uncompressed_textures")
    big_rgba = [resource for resource in resources
                if resource.get("kind") == "texture" and resource.get("format") in ("RGBA8", "RGB8", "RGBA", "RGB")
                and resource.get("bytes", 0) >= thresholds["minTextureBytes"]]
    if big_rgba:
        sites = sorted({resource.get("madeAt", "") for resource in big_rgba if resource.get("madeAt")})
        add("uncompressed_textures", f"{len(big_rgba)} uncompressed textures take {sum(r['bytes'] for r in big_rgba) / 1024:.0f} KB",
            evidence=[{"metric": "resources.largest[].bytes", "value": big_rgba[0].get("bytes", 0),
                       "threshold": thresholds["minTextureBytes"]}], where=sites or ["textures"])
    thresholds = rule("textures_without_mipmaps")
    no_mips = [resource for resource in resources
               if resource.get("kind") == "texture" and resource.get("levels", 0) <= 1
               and max(resource.get("width", 0), resource.get("height", 0)) >= thresholds["minSide"]]
    if no_mips:
        sites = sorted({resource.get("madeAt", "") for resource in no_mips if resource.get("madeAt")})
        add("textures_without_mipmaps", f"{len(no_mips)} textures of {max(r.get('width', 0) for r in no_mips)} pixels or more have no mipmaps",
            evidence=[{"metric": "resources.largest[].levels", "value": no_mips[0].get("levels", 0), "threshold": 2}], where=sites or ["textures"])

    # --- File I/O.
    files_summary = report.get("files") or {}
    if files_summary.get("calls"):
        slowest_call = (files_summary.get("slowest") or [None])[0]
        slow_frames = frames.get("slowest") or []
        thresholds = rule("file_io_in_frame")
        slow_frame = max(slow_frames, key=lambda frame: frame["milliseconds"]) if slow_frames else None
        if slow_frame and timings_ok:
            start = max(0.0, slow_frame["at"] - slow_frame["milliseconds"])
            call_pool = file_calls if file_calls is not None else (files_summary.get("slowest") or [])
            in_frame = [call for call in call_pool if start <= call.get("at", -1.0) <= slow_frame["at"]]
            busy_ms = sum(call.get("milliseconds", 0.0) for call in in_frame)
            if busy_ms >= thresholds["minCallMs"]:
                top_call = max(in_frame, key=lambda call: call.get("milliseconds", 0.0))
                sites = sorted({call.get("from", "") for call in in_frame if call.get("from")}, key=lambda site: -sum(
                    call.get("milliseconds", 0.0) for call in in_frame if call.get("from") == site))
                add("file_io_in_frame", f"{len(in_frame)} file calls in the {slow_frame['milliseconds']:.1f} ms frame "
                    f"{slow_frame['frame']} take {busy_ms:.1f} ms",
                    cost=busy_ms / count,
                    evidence=[{"metric": "files calls in slow frame", "value": round(busy_ms, 2),
                               "threshold": thresholds["minCallMs"]}], where=sites[:3] or [top_call.get("from", "")])
                in_slow = True
            else:
                in_slow = False
        else:
            in_slow = False
        if (not in_slow and slowest_call and slowest_call.get("milliseconds", 0) >= thresholds["minCallMs"] and timings_ok):
            per_frame_ms = files_summary.get("milliseconds", 0.0) / count
            if per_frame_ms >= thresholds["minPerFrameMs"]:
                add("file_io_in_frame", f"{slowest_call['operation']} of {slowest_call['path']} takes {slowest_call['milliseconds']:.1f} ms",
                    cost=per_frame_ms,
                    evidence=[{"metric": "files.slowest[0].milliseconds", "value": round(slowest_call["milliseconds"], 2),
                               "threshold": thresholds["minCallMs"]}], where=[slowest_call.get("from", "")])
        thresholds = rule("small_reads")
        for path, entry in (files_summary.get("byPath") or {}).items():
            reads = entry.get("reads", 0)
            if reads >= thresholds["minReads"] and entry.get("readBytes", 0) / reads <= thresholds["maxBytesPerRead"] and entry.get("readMilliseconds", 0) >= thresholds["minMs"]:
                add("small_reads", f"{reads} reads of {path} average {entry.get('readBytes', 0) / reads:.0f} bytes",
                    evidence=[{"metric": "files.byPath[].readBytes/reads", "value": round(entry.get("readBytes", 0) / reads, 1),
                               "threshold": thresholds["maxBytesPerRead"]}], where=[path])
                break
        thresholds = rule("long_seeks")
        for path, entry in (files_summary.get("byPath") or {}).items():
            if entry.get("largestSeekBytes", 0) >= thresholds["minSeekBytes"]:
                add("long_seeks", f"{path} has seeks of up to {entry['largestSeekBytes'] / 1024:.0f} KB",
                    evidence=[{"metric": "files.byPath[].largestSeekBytes", "value": entry["largestSeekBytes"],
                               "threshold": thresholds["minSeekBytes"]}], where=[path])
                break

    # --- Threads.
    blocks = report.get("blocks") or {}
    if blocks.get("count"):
        by_kind = blocks.get("byKind") or {}
        lock_ms = sum(entry.get("milliseconds", 0.0) for name, entry in by_kind.items() if name in ("critical section", "mutex"))
        if timings_ok and lock_ms / count >= rule("lock_contention")["minMsPerFrame"]:
            site = next((entry.get("site", "") for entry in (blocks.get("bySite") or []) if any(k in entry.get("site", "") for k in ("lock", "Lock", "mutex", "critical"))),
                        (blocks.get("bySite") or [{}])[0].get("site", ""))
            add("lock_contention", f"Threads wait {lock_ms / count:.2f} ms a frame on locks",
                cost=lock_ms / count,
                evidence=[{"metric": "blocks.byKind.lock.milliseconds", "value": round(lock_ms, 2),
                           "threshold": round(rule("lock_contention")["minMsPerFrame"] * count, 2)}], where=[site])
        sleep_ms = (by_kind.get("sleep") or {}).get("milliseconds", 0.0)
        if timings_ok and sleep_ms / count >= rule("sleep_in_frame")["minMsPerFrame"]:
            site = (blocks.get("bySite") or [{}])[0].get("site", "")
            add("sleep_in_frame", f"Sleeping takes {sleep_ms / count:.2f} ms a frame",
                cost=sleep_ms / count,
                evidence=[{"metric": "blocks.byKind.sleep.milliseconds", "value": round(sleep_ms, 2),
                           "threshold": round(rule("sleep_in_frame")["minMsPerFrame"] * count, 2)}], where=[site])
    switches = report.get("switches")
    if switches and timings_ok:
        preempt_ms = sum(entry.get("milliseconds", 0.0) for entry in (switches.get("preemptions") or []))
        if preempt_ms / count >= rule("preempted_span")["minPreemptMsPerFrame"]:
            top = (switches.get("preemptions") or [{}])[0]
            add("preempted_span", f"Preemptions take {preempt_ms / count:.2f} ms a frame across {switches.get('count', 0)} switches",
                cost=0.0, evidence=[{"metric": "switches.preemptions[].milliseconds", "value": round(preempt_ms, 2),
                                     "threshold": round(rule("preempted_span")["minPreemptMsPerFrame"] * count, 2)}],
                where=[f"{top.get('from', '?')} -> {top.get('to', '?')}"])

    # --- Audio.
    audio = report.get("audio")
    if audio:
        spans = report.get("spans") or {}
        mix_span = next(((name, entry) for name, entry in spans.items() if "SDL mix" in name or "audio" in name.lower() and "mix" in name.lower()), None)
        if mix_span and timings_ok:
            name, entry = mix_span
            self_ms = entry.get("selfMilliseconds", 0.0) / count
            if self_ms >= rule("software_mixing_cost")["minMsPerFrame"]:
                where = []
                for line in (cpu.get("titleLines") or [])[:1] + (cpu.get("hottestLines") or [])[:1]:
                    if line.get("line") and line["line"] not in where:
                        where.append(line["line"])
                if cpu.get("self") and cpu["self"][0].get("function", "") not in where:
                    where.append(cpu["self"][0].get("function", ""))
                where.append(name)
                add("software_mixing_cost", f"{name} takes {self_ms:.2f} ms a frame on the audio thread",
                    cost=self_ms,
                    evidence=[{"metric": f"spans.{name}.selfMilliseconds", "value": round(self_ms, 2),
                               "threshold": rule("software_mixing_cost")["minMsPerFrame"]}], where=where)
        buffered = audio.get("streamBufferedMilliseconds") or {}
        dry = audio.get("dryMarks", 0)
        thresholds = rule("stream_underruns")
        if dry >= thresholds["minDryMarks"] or (buffered.get("min") is not None and buffered["min"] < thresholds["minBufferedMs"]):
            add("stream_underruns", f"The audio stream runs dry {dry} times (lowest buffer {buffered.get('min', '?')} ms)",
                evidence=[{"metric": "audio.dryMarks", "value": dry, "threshold": thresholds["minDryMarks"]}], where=["audio stream"])

    # --- Hardware counters.
    counter_summary = (report.get("cpu") or {}).get("counters")
    if counter_summary:
        events_ = counter_summary.get("events") or []
        totals = counter_summary.get("totals") or [0, 0]
        seconds = counter_summary.get("seconds") or 0.0
        milliseconds = seconds * 1000.0
        top_function = ((counter_summary.get("functions") or [{}])[0]).get("function", "")

        def count_rate(event, unit):
            if event not in events_:
                return 0.0
            value = totals[events_.index(event)]
            if unit == "ms":
                return value / milliseconds if milliseconds else 0.0
            if unit == "1000":
                inst = totals[events_.index("INST_RETIRED")] if "INST_RETIRED" in events_ else 0
                return value / inst * 1000.0 if inst else 0.0
            return value / seconds if seconds else 0.0

        thresholds = rule("cache_misses")
        lines_rate = count_rate("DCU_LINES_IN", "ms") + count_rate("L2_LINES_IN", "ms")
        if ("DCU_LINES_IN" in events_ or "L2_LINES_IN" in events_) and lines_rate >= thresholds["minLinesPerMs"]:
            where = []
            for line in (cpu.get("titleLines") or [])[:1] + (cpu.get("hottestLines") or [])[:1]:
                if line.get("line") and line["line"] not in where:
                    where.append(line["line"])
            if top_function and top_function not in where:
                where.append(top_function)
            add("cache_misses", f"Cache line fills run at {lines_rate:.1f} per ms",
                evidence=[{"metric": "cpu.counters.rates", "value": round(lines_rate, 2), "threshold": thresholds["minLinesPerMs"]}],
                where=where)
        if "BR_MISS_PRED_RETIRED" in events_:
            rate = count_rate("BR_MISS_PRED_RETIRED", "1000")
            if rate >= rule("branch_mispredictions")["minRatePer1000"]:
                add("branch_mispredictions", f"Branch mispredictions run at {rate:.1f} per 1,000 instructions",
                    evidence=[{"metric": "cpu.counters.rates", "value": round(rate, 2),
                               "threshold": rule("branch_mispredictions")["minRatePer1000"]}], where=[top_function] if top_function else [])
        if "FP_ASSIST" in events_:
            rate = count_rate("FP_ASSIST", "1000")
            if rate >= rule("float_assists")["minRatePer1000"]:
                add("float_assists", f"Microcode assists run at {rate:.1f} per 1,000 instructions",
                    evidence=[{"metric": "cpu.counters.rates", "value": round(rate, 2),
                               "threshold": rule("float_assists")["minRatePer1000"]}], where=[top_function] if top_function else [])
        if "PARTIAL_RAT_STALLS" in events_:
            rate = count_rate("PARTIAL_RAT_STALLS", "ms")
            if rate >= rule("partial_register_stalls")["minRatePerMs"]:
                add("partial_register_stalls", f"Partial-register stalls run at {rate:.1f} per ms",
                    evidence=[{"metric": "cpu.counters.rates", "value": round(rate, 2),
                               "threshold": rule("partial_register_stalls")["minRatePerMs"]}], where=[top_function] if top_function else [])

    # --- NV2A findings -> unified findings.
    nv2a = report.get("nv2a") or {}
    nv2a_map = {
        "F1": "nv2a_dead_combiner_stage", "F2": "nv2a_texture_bound_unread", "F3": "nv2a_long_combiner_setup",
        "F4": "nv2a_anisotropy_on", "F5": "nv2a_texture_no_mipmaps", "F6": "nv2a_linear_texture",
        "F7": "nv2a_texture_shader_unused", "F8": "nv2a_clip_planes_take_stages", "F9": "nv2a_heavy_vertex_load",
        "F10": "nv2a_depth_culling_off", "F11": "nv2a_unmeasured_draws", "F12": "nv2a_depth_only_clear",
        "F13": "nv2a_always_depth_write", "F14": "nv2a_unindexed_triangles", "F15": "nv2a_fat_vertices",
        "F16": "nv2a_vertex_cache_order", "F17": "nv2a_target_not_cullable",
    }
    for entry in nv2a.get("findings") or []:
        rule_id = nv2a_map.get(entry.get("id"))
        if not rule_id:
            continue
        details = entry.get("details") or {}
        if rule_id == "nv2a_dead_combiner_stage" and not details.get("dead stages"):
            # A fixed-function draw's single copy-only combiner stage is the GL's normal set-up, not a title problem.
            continue
        detail_text = ", ".join(f"{name} {value}" for name, value in details.items())
        summary = entry.get("what", rule_id).replace("-", " ")
        if detail_text:
            summary += f" ({detail_text})"
        cost = entry.get("costMilliseconds", entry.get("gpuMilliseconds", 0.0)) if timings_ok else 0.0
        # Every call site that carries the finding, the costliest first, each with the GPU time counted for it.
        sites = [site for site in (entry.get("sites") or []) if site.get("site")]
        where = [site["site"] for site in sites[:3]]
        site_rows = []
        for site in sites:
            site_ms = site.get("costMilliseconds", site.get("gpuMilliseconds", 0.0)) if timings_ok else 0.0
            row = {"site": site["site"], "draws": site.get("draws", 0), "costMs": round(site_ms, 3)}
            if site["site"] in (entry.get("vertexBoundSites") or []) and site_ms <= 0:
                row["note"] = "not counted: this draw's GPU time is its vertex work"
            site_rows.append(row)
        if not where and entry.get("where"):
            where = [entry["where"]]
        extra = {"sites": site_rows} if len(site_rows) > 1 else {}
        add(rule_id, summary, cost=cost,
            evidence=[{"metric": "nv2a.findings[].costMilliseconds", "value": round(cost, 3), "threshold": 0},
                      {"metric": "nv2a.findings[].gpuMilliseconds", "value": round(entry.get("gpuMilliseconds", 0.0), 3),
                       "threshold": 0}],
            where=where, confidence="measured" if entry.get("gpuMilliseconds", 0.0) > 0 else "static",
            source_finding=entry.get("id"), **extra)

    # --- Order: capture-quality first; specific causes before a span that merely owns the frame; severity, then cost.
    severity_rank = {"high": 0, "medium": 1, "low": 2, "info": 3}
    order = {rule_id: index for index, rule_id in enumerate(PROFILE_FINDING_RULES)}
    specific = {"hot_function", "hot_line", "kernel_time", "worker_thread_load", "immediate_mode_draws",
                "state_resent_per_draw", "client_arrays_staged", "combiner_setups_built", "cache_misses",
                "branch_mispredictions", "float_assists", "partial_register_stalls"}
    if any(item["id"] in specific for item in findings):
        findings = [item for item in findings if item["id"] != "span_dominates"]
    quality_findings.sort(key=lambda item: (-item["costMsPerFrame"], severity_rank.get(item["severity"], 9), order.get(item["id"], 999)))
    findings.sort(key=lambda item: (severity_rank.get(item["severity"], 9), -item["costMsPerFrame"], order.get(item["id"], 999)))
    findings = quality_findings + findings

    # --- Verdict.
    performance = [item for item in findings if item["category"] != "capture"]
    if not frames.get("count", 0):
        status = "unknown"
        bottleneck = "unknown"
        summary = "No frames ended through the SDK: capture a title that swaps frames or calls profile::EndFrame."
    elif xemu:
        status = "counts_only"
        bottleneck = "unknown"
        summary = f"xemu capture ({frames.get('count', 0)} frames, {average:.1f} ms average): timings are the host PC's; counts and static facts only"
    elif over_budget > 0:
        status = "over_budget"
        if any(item["id"] == "gpu_bound" for item in performance):
            bottleneck = "gpu"
            label = "GPU-bound"
        elif any(item["id"] == "cpu_bound" for item in performance):
            bottleneck = "cpu"
            label = "CPU-bound"
        else:
            bottleneck = "unknown"
            label = "budget exceeded"
        summary = (f"OVER BUDGET, {label}. {average:.1f} ms average against {budget:g} ms, "
                   f"{over_budget} of {counted} frames over.{measured_note}")
    else:
        status = "within_budget"
        bottleneck = "none"
        summary = (f"ON BUDGET. {average:.1f} ms average against {budget:g} ms, "
                   f"{over_budget} of {counted} frames over.{measured_note}")
    # A leak or an audio stream that runs dry is a defect whatever the frame time is.
    off_frame = next((item for item in performance if item["id"] in PROFILE_OFF_FRAME_FINDINGS), None)
    if off_frame is not None and status == "within_budget":
        next_step = (f"fix {findings.index(off_frame) + 1} ({off_frame['id']}), which the frame budget does not cover; capture again, "
                     "then `xodk profile compare before.xprof after.xprof`")
    elif performance and status == "within_budget":
        # Nothing to fix on a capture that holds its budget: the findings then only say where the time that is left goes.
        next_step = "no action needed; the frame is within budget, and the findings show where the rest of its time goes"
    elif performance:
        first = performance[0]
        next_step = (f"fix 1 ({first['id']}), capture again, then `xodk profile compare before.xprof after.xprof`")
    elif status == "over_budget":
        next_step = "capture with `bin/xodk profile capture --for draws` for the CPU and draw detail"
    elif status == "within_budget":
        next_step = "no action needed; the frame is within budget"
    else:
        next_step = "capture a drawing title, or check that it ends frames through the SDK"
    verdict = {"status": status, "bottleneck": bottleneck, "summary": summary, "trust": trust_level,
               "trustSummary": trust_text, "next": next_step, "capturedWith": profile_report_capture_options(capture, report)}
    quality = {"trust": trust_level, "summary": trust_text, "problems": problems, "overwritten": lost,
               "gaps": len(gaps), "stacksCutShare": round(cut_share, 3), "xemu": xemu,
               "omittedFeatures": list(omitted)}
    return verdict, quality, findings


def profile_report_data(capture, budget_ms=None, finding_settings=None):
    """What a capture says: frames (and the slowest), each thread's spans by name (calls, total and self time), waits, the
    GPU's frames and passes, counters and marks. Times in milliseconds. budget_ms: the frame budget to judge frames
    against (default: the capture's budgetMs, else the display's period from the title's refresh rate)."""
    cycles = capture["cyclesPerSecond"] / 1000.0
    names = capture["names"]
    code_frames = profile_code_frames(capture)
    call_stacks = capture.get("callStacks") or []
    frames, gpu_frames, gpu_passes, counters, marks = [], [], {}, {}, {}
    draws, last_draw, draws_by_sequence = [], {}, {}
    frame_counters, scope_counters = [], {}
    snapshots, last_resource = [], None
    file_stacks, file_calls, last_file_call = {}, [], {}
    count_series = {}
    tracked_counters = {"allocations a frame", "frees a frame", "allocated bytes a frame", "freed bytes a frame",
                        "audio voices in use", "audio voices total", "audio stream buffered ms", "audio dsp load",
                        "depth-only clears leaving stencil a frame", "GL_ALWAYS depth writes a frame",
                        "free memory", "heap used", "GPU heap used"}
    span_intervals = {}
    spans, waits = {}, {}
    stacks, wait_stacks, threads = {}, {}, set()
    block_stacks, block_calls = {}, []
    scope_spans, last_span_end = [], {}
    last_frame_time = None
    frame_intervals, vblank_times = [], []
    unmeasured_counts, unmeasured_frame = {}, None
    combiner_setups, programs, sampling_by_thread = {}, {}, {}
    targets, target_by_thread = {}, {}
    frame_positions = []
    current_frame, last_frame_value = 1, 0
    first_time = capture["events"][0][1] if capture["events"] else 0
    for sequence, time_, thread, kind, name_index, value, extra in capture["events"]:
        kind = PROFILE_EVENT_TYPES.get(kind, "?")
        block_object = name_index
        name = "" if kind in ("block_begin", "block_end") or name_index is not None and kind in (
            "pipeline_combiners", "pipeline_program", "draw_pipeline", "draw_sampling", "target", "draw_geometry",
            "draw_position", "frame_position") else names[name_index]
        threads.add(thread)
        if kind == "frame":
            if last_frame_time is not None:
                frames.append({"frame": value, "milliseconds": (time_ - last_frame_time) / cycles, "at": (time_ - first_time) / cycles})
                frame_intervals.append((last_frame_time, time_))
            last_frame_time = time_
            last_frame_value = value
            current_frame = value + 1
        elif kind == "vblank":
            vblank_times.append(time_)
        elif kind in ("begin", "wait_begin"):
            (stacks if kind == "begin" else wait_stacks).setdefault(thread, []).append([name, time_, 0])
        elif kind in ("end", "wait_end"):
            stack = (stacks if kind == "end" else wait_stacks).get(thread)
            if not stack:
                continue
            opened, started, children = stack.pop()
            if kind == "end":
                span_intervals.setdefault(thread, []).append((started, time_, opened))
                last_span_end[thread] = (opened, started, time_)
            total = time_ - started
            table = spans if kind == "end" else waits
            entry = table.setdefault(opened, {"calls": 0, "milliseconds": 0.0, "selfMilliseconds": 0.0, "longest": 0.0})
            entry["calls"] += 1
            entry["milliseconds"] += total / cycles
            entry["selfMilliseconds"] += (total - children) / cycles
            entry["longest"] = max(entry["longest"], total / cycles)
            if kind == "end":
                entry["value"] = entry.get("value", 0) + value
            if stack:
                stack[-1][2] += total
        elif kind == "gpu_frame":
            gpu_frames.append({"frame": extra, "milliseconds": value / 1e6})
        elif kind == "gpu_pass":
            entry = gpu_passes.setdefault(name, {"frames": 0, "milliseconds": 0.0, "longest": 0.0, "values": []})
            entry["frames"] += 1
            entry["values"].append(value / 1e6)
            entry["milliseconds"] += value / 1e6
            entry["longest"] = max(entry["longest"], value / 1e6)
        elif kind == "count":
            if name in PROFILE_UNMEASURED_COUNTERS:
                unmeasured_counts[PROFILE_UNMEASURED_COUNTERS[name]] = value
                unmeasured_frame = last_frame_value or max(0, current_frame - 1)
                continue
            entry = counters.setdefault(name, {"lowest": value, "highest": value, "last": value})
            entry["lowest"] = min(entry["lowest"], value)
            entry["highest"] = max(entry["highest"], value)
            entry["last"] = value
            if name in tracked_counters:
                count_series.setdefault(name, []).append(value)
        elif kind == "mark":
            marks[name] = marks.get(name, 0) + 1
        elif kind in ("frame_counters", "scope_counters"):
            fields = value if isinstance(value, list) else [value & 0xFFFFFFFF, (value & 0xFFFFFFFFFFFFFFFF) >> 32]
            if kind == "frame_counters":
                frame_counters.append((extra, fields))
            else:
                entry = scope_counters.setdefault(name, {"calls": 0, "total": [0, 0]})
                entry["calls"] += 1
                entry["total"][0] += fields[0]
                entry["total"][1] += fields[1]
                ended = last_span_end.get(thread)
                if ended is not None and ended[0] == name:
                    span_start, span_end = ended[1], ended[2]
                else:
                    span_start = span_end = time_
                scope_spans.append({"name": name, "thread": thread, "start": span_start, "end": span_end, "counters": fields})
        elif kind == "draw":
            open_spans = stacks.get(thread) or []
            last_draw[thread] = {"cycles": value & 0xFFFFFFFF, "elements": value >> 32, "span": open_spans[-1][0] if open_spans else "",
                                 "site": name or "(the SDK's own)", "parts": [0] * 9, "groups": 0, "stagedBytes": 0,
                                 "at": (time_ - first_time) / cycles, "frame": current_frame}
            if thread in target_by_thread:
                last_draw[thread]["target"] = target_by_thread[thread]
            if thread in sampling_by_thread:
                last_draw[thread]["sampling"] = sampling_by_thread[thread]
            draws.append(last_draw[thread])
            draws_by_sequence[sequence] = last_draw[thread]
        elif kind == "draw_parts" and thread in last_draw:
            fields = value if isinstance(value, list) else [(value >> shift) & 0xFFFF for shift in (0, 16, 32, 48)]
            last_draw[thread]["parts"][0:5] = list(fields) + [extra * 16]
        elif kind == "draw_setup" and thread in last_draw:
            fields = value if isinstance(value, list) else [(value >> shift) & 0xFFFF for shift in (0, 16, 32, 48)]
            last_draw[thread]["parts"][5:9] = list(fields)
        elif kind == "draw_state" and thread in last_draw:
            last_draw[thread]["groups"] = value
            last_draw[thread]["stagedBytes"] = extra * 64
        elif kind == "block_begin":
            block_stacks.setdefault(thread, []).append((extra, block_object, time_, value))
        elif kind == "block_end" and block_stacks.get(thread):
            kind_code, object_address, started, call_stack = block_stacks[thread].pop()
            call = {"kind": PROFILE_BLOCK_KINDS[kind_code] if 0 <= kind_code < len(PROFILE_BLOCK_KINDS) else "other",
                    "object": object_address, "thread": thread, "milliseconds": (time_ - started) / cycles,
                    "at": (started - first_time) / cycles}
            if isinstance(call_stack, int) and 0 < call_stack <= len(call_stacks):
                frames_ = [code_frames[index] for index in call_stacks[call_stack - 1]]
                call["from"] = profile_site_label(frames_)
                call["stack"] = profile_stack_labels(frames_)
            block_calls.append(call)
        elif kind == "file_begin":
            file_stacks.setdefault(thread, []).append((name, time_, extra, value))
        elif kind == "file_end" and file_stacks.get(thread):
            path, started, operation, stack = file_stacks[thread].pop()
            call = {"path": path, "operation": PROFILE_FILE_OPERATIONS[operation] if operation < 4 else "?",
                    "milliseconds": (time_ - started) / cycles, "bytes": value, "at": (started - first_time) / cycles}
            if isinstance(stack, int) and 0 < stack <= len(call_stacks):
                frames_ = [code_frames[index] for index in call_stacks[stack - 1]]
                call["from"] = profile_site_label(frames_)
                call["stack"] = profile_stack_labels(frames_)
            file_calls.append(call)
            last_file_call[thread] = call
        elif kind == "file_offset":
            call = last_file_call.get(thread)
            if call is not None and call["path"] == name:
                call["offset"] = value
        elif kind == "snapshot":
            snapshots.append({"owner": name, "at": (time_ - first_time) / cycles, "snapshot": extra, "resources": []})
            last_resource = snapshots[-1]["resources"]
        elif kind == "resource" and last_resource is not None:
            last_resource.append({"kind": name, "name": value >> 32, "bytes": value & 0xFFFFFFFF, "levels": extra})
        elif kind == "resource_shape" and last_resource:
            width, height, depth, format_ = value if isinstance(value, list) else [(value >> shift) & 0xFFFF for shift in (0, 16, 32, 48)]
            last_resource[-1].update({"width": width, "height": height, "depth": depth, "format": profile_format_name(format_), "faces": extra})
            if name:
                last_resource[-1]["madeAt"] = name
        elif kind == "draw_picture" and isinstance(value, list) and value[0] in draws_by_sequence:
            draws_by_sequence[value[0]]["picture"] = value[1]
            draws_by_sequence[value[0]]["upsideDown"] = bool(value[2])
        elif kind == "draw_gpu" and isinstance(value, list) and value[0] in draws_by_sequence:
            draws_by_sequence[value[0]]["gpuNanoseconds"] = value[1]
            draws_by_sequence[value[0]]["pixels"] = value[2]
        elif kind == "pipeline_combiners":
            combiner_setups[name_index] = profile_decode_combiner_setup(name_index, extra, value)
        elif kind == "pipeline_program":
            programs[name_index] = profile_decode_program(name_index, extra, value)
        elif kind == "draw_pipeline" and thread in last_draw:
            last_draw[thread]["setupNumber"] = name_index
            last_draw[thread]["pipeline"] = profile_decode_draw_pipeline(name_index, value, extra)
        elif kind == "draw_sampling":
            state = profile_decode_sampling(value, extra)
            sampling_by_thread[thread] = state
            if thread in last_draw:
                last_draw[thread]["sampling"] = state
        elif kind == "target":
            targets[name_index] = profile_decode_target(name_index, value)
            target_by_thread[thread] = name_index
        elif kind == "draw_geometry" and thread in last_draw:
            last_draw[thread]["geometry"] = profile_decode_draw_geometry(value, extra)
        elif kind == "draw_position" and thread in last_draw:
            last_draw[thread]["pushBufferPosition"] = value
        elif kind == "frame_position":
            frame_positions.append({"frame": extra, "time": time_, "position": value})
    measured_draws = [draw for draw in draws if "gpuNanoseconds" in draw]
    captured_frame_number = unmeasured_frame if unmeasured_frame is not None else (measured_draws[0].get("frame") if measured_draws else None)
    captured_frame_draws = [draw for draw in draws if captured_frame_number is not None and draw.get("frame") == captured_frame_number]
    profile_typical_draw_times(measured_draws, gpu_passes)
    if unmeasured_counts:
        # A measured draw's GPU time runs from the report after the draw before to its own report: unmeasured draws
        # between the two are charged to it. Unmeasured draws before the first measured draw are before its first
        # report and are not charged to it.
        seen_measured = pending_unmeasured = False
        for draw in captured_frame_draws:
            if "gpuNanoseconds" in draw:
                if pending_unmeasured:
                    draw["includesUnmeasured"] = True
                pending_unmeasured = False
                seen_measured = True
            elif seen_measured:
                pending_unmeasured = True
    captured_unmeasured = ({cause: int(unmeasured_counts.get(cause, 0)) for cause in PROFILE_UNMEASURED_CAUSES}
                           if unmeasured_counts else None)
    for target in targets.values():
        target.update({"draws": 0, "vertices": 0, "pixels": 0, "gpuMilliseconds": 0.0, "titleDisabledDraws": 0,
                       "stencilFailDraws": 0})
    for draw in draws:
        target = targets.get(draw.get("target"))
        if target is None:
            continue
        target["draws"] += 1
        target["vertices"] += draw.get("elements", 0)
        if "gpuNanoseconds" in draw:
            target["pixels"] += draw.get("pixels", 0)
            target["gpuMilliseconds"] += draw["gpuNanoseconds"] / 1e6
        pipeline = draw.get("pipeline")
        if pipeline:
            if "title turned it off" in pipeline.get("depthCullingOff", []):
                target["titleDisabledDraws"] += 1
            if "stencil fail operation" in pipeline.get("depthCullingOff", []):
                target["stencilFailDraws"] += 1
    nv2a_summary = profile_nv2a_summary(draws, combiner_setups, programs, captured_unmeasured, max(len(frames), 1),
                                        finding_settings, targets=targets, count_series=count_series,
                                        hardware=capture.get("nv2aHardware"))
    gpu_sampling = profile_gpu_sampling_summary(capture, draws, nv2a_summary, frame_positions, cycles)
    # The frame the profiler measures draw by draw waits for the GPU after every draw, so its length is the profiler's
    # and not the title's. It stays in the frame list, marked, and out of the frame statistics and the over-budget count.
    measured_frame_numbers = {draw.get("frame") for draw in measured_draws}
    if unmeasured_frame is not None:
        measured_frame_numbers.add(unmeasured_frame)
    measured_frames = [frame for frame in frames if frame["frame"] in measured_frame_numbers]
    if measured_frames and len(measured_frames) * 2 <= len(frames):
        for frame in measured_frames:
            frame["measured"] = True
    else:
        measured_frames = []
    counted_frames = [frame for frame in frames if not frame.get("measured")]
    frame_times = [frame["milliseconds"] for frame in counted_frames]
    seconds = (capture["events"][-1][1] - first_time) / cycles / 1000.0 if capture["events"] else 0.0
    if budget_ms is not None:
        budget_ms, budget_source = float(budget_ms), "--budget"
    elif capture.get("budgetMs") is not None:
        budget_ms = float(capture["budgetMs"])
        budget_source = capture.get("budgetSource") or "recorded with the capture"
    else:
        budget_ms, budget_source = profile_budget(capture["events"], capture.get("video", ""))
    sorted_times = sorted(frame_times)

    def percentile(percent):
        if not sorted_times:
            return 0.0
        position = (len(sorted_times) - 1) * percent / 100.0
        lower = int(position)
        upper = min(lower + 1, len(sorted_times) - 1)
        return sorted_times[lower] + (sorted_times[upper] - sorted_times[lower]) * (position - lower)

    # A frame counts as over budget once it exceeds it by more than 3%: jitter around a vertical blank stays on budget.
    over_budget = [time_ > budget_ms * 1.03 for time_ in frame_times]
    longest_run = run = 0
    for flag in over_budget:
        run = run + 1 if flag else 0
        longest_run = max(longest_run, run)
    histogram = []
    if frame_times:
        histogram = [0] * (int(max(frame_times)) + 1)
        for time_ in frame_times:
            histogram[min(int(time_), len(histogram) - 1)] += 1
    # Frames by the number of vertical blanks they spanned (only when the capture has VBLANK events).
    blanks = []
    if vblank_times and frame_intervals:
        vblank_times.sort()
        counts = [bisect.bisect_right(vblank_times, end) - bisect.bisect_right(vblank_times, start) for start, end in frame_intervals]
        blanks = [0] * (max(counts) + 1)
        for count in counts:
            blanks[count] += 1
    thread_names = profile_thread_names(capture)
    blocks_summary = profile_block_summary(block_calls, thread_names)
    switch_summary = profile_switch_summary(capture, cycles, thread_names)
    adjusted_counters, adjusted_spans = profile_adjust_span_counters(scope_counters, scope_spans, capture.get("switches"))
    cpu_summary = profile_cpu_summary(capture, span_intervals, threads)
    counter_summary = profile_counter_summary(capture, frame_counters, adjusted_counters)
    if counter_summary:
        if adjusted_spans:
            counter_summary["spanPreemptionsSubtracted"] = adjusted_spans
        cpu_summary["counters"] = counter_summary
    frame_count = max(len(frames), 1)
    for entry in spans.values():
        entry["msPerFrame"] = entry["milliseconds"] / frame_count
        entry["selfMsPerFrame"] = entry["selfMilliseconds"] / frame_count
        entry["longestMilliseconds"] = entry["longest"]
    for entry in waits.values():
        entry["msPerFrame"] = entry["milliseconds"] / frame_count
        entry["longestMilliseconds"] = entry["longest"]
    report = {
        "title": capture.get("title", ""), "console": capture.get("console", ""), "seconds": seconds, "threads": len(threads),
        "frames": {"count": len(frames), "counted": len(counted_frames),
                   "averageMilliseconds": sum(frame_times) / len(frame_times) if frame_times else 0.0,
                   "longestMilliseconds": max(frame_times, default=0.0), "budgetMs": budget_ms, "budgetSource": budget_source,
                   "p50Milliseconds": percentile(50), "p90Milliseconds": percentile(90), "p95Milliseconds": percentile(95),
                   "p99Milliseconds": percentile(99), "overBudget": sum(over_budget), "longestOverBudgetRun": longest_run,
                   "histogram": histogram, "blanks": blanks,
                   "slowest": sorted(counted_frames, key=lambda frame: -frame["milliseconds"])[:10],
                   "measured": [{"frame": frame["frame"], "milliseconds": frame["milliseconds"], "at": frame["at"]}
                                for frame in measured_frames]},
        "spans": dict(sorted(spans.items(), key=lambda item: -item[1]["selfMilliseconds"])),
        "waits": dict(sorted(waits.items(), key=lambda item: -item[1]["milliseconds"])),
        "gpu": {"frames": len(gpu_frames), "averageMilliseconds": sum(frame["milliseconds"] for frame in gpu_frames) / len(gpu_frames)
                if gpu_frames else 0.0, "longestMilliseconds": max((frame["milliseconds"] for frame in gpu_frames), default=0.0),
                "passes": {name: {"averageMilliseconds": entry["milliseconds"] / entry["frames"], "longestMilliseconds": entry["longest"],
                                  "totalMilliseconds": entry["milliseconds"], "msPerFrame": entry["milliseconds"] / frame_count,
                                  "frames": entry["frames"]} for name, entry in gpu_passes.items()}},
        "counters": counters, "marks": marks, "blocks": blocks_summary, "overwritten": capture.get("overwritten", 0),
        "gaps": capture.get("gaps", []),
        "draws": profile_draw_summary(draws, cycles, max(len(frames), 1)),
        "files": profile_file_summary(file_calls),
        "pictures": profile_picture_summary(capture, [draw for draw in draws if "picture" in draw], cycles),
        "cpu": cpu_summary,
        "allocations": profile_allocation_summary(capture, code_frames, max(len(frames), 1), count_series),
        "audio": profile_audio_summary(count_series, marks),
        "memory": profile_memory_summary(counters),
        "resources": profile_resource_summary(snapshots),
        "capturedFrame": profile_captured_frame(measured_draws, cycles, counters.get("screen pixels", {}).get("last", 0),
                                                captured_unmeasured, captured_frame_draws),
    }
    if nv2a_summary is not None:
        report["nv2a"] = nv2a_summary
    if gpu_sampling is not None:
        report["gpuSampling"] = gpu_sampling
    if thread_names:
        report["threadNames"] = {f"{thread:08x}": name for thread, name in sorted(thread_names.items())}
    thread_rows = []
    for entry in capture.get("threads") or []:
        if isinstance(entry, list) and len(entry) >= 2:
            row = {"thread": entry[0], "name": entry[1]}
            if len(entry) >= 6:
                row.update({"state": entry[2], "priority": entry[3], "switches": entry[4], "kernelMilliseconds": entry[5]})
            thread_rows.append(row)
    if any("kernelMilliseconds" in row for row in thread_rows):
        report["threadsTable"] = thread_rows
    if switch_summary:
        report["switches"] = switch_summary
    memory_map = profile_memory_map(capture, snapshots, cycles, first_time)
    if memory_map:
        report["memoryMap"] = memory_map
    snapshot_diff = profile_snapshot_diff(snapshots)
    if snapshot_diff:
        report["snapshotDiff"] = snapshot_diff
    if capture.get("oxosMemory"):
        report["oxosMemory"] = capture["oxosMemory"]
    report["reportVersion"] = PROFILE_REPORT_VERSION
    report["capturedWith"] = profile_report_capture_options(capture, report)
    verdict, quality, findings = profile_diagnose(capture, report, draws, count_series, cycles, file_calls)
    report["verdict"] = verdict
    report["captureQuality"] = quality
    report["findings"] = findings
    return report


def profile_picture_summary(capture, draws, cycles):
    """The frame's draws that have a picture (--pictures), in the order they were drawn: the picture (its offset in the
    capture's pictures, its size), the span, the CPU time, indices or vertices, and the state groups sent."""
    pictures = {item[0]: item for item in (capture.get("pictures") or {}).get("items", [])}
    draws = [draw for draw in draws if draw["picture"] in pictures]
    if not draws:
        return {"count": 0}
    return {"count": len(draws),
            "draws": [{"draw": order, "picture": draw["picture"], "width": pictures[draw["picture"]][1], "height": pictures[draw["picture"]][2],
                       "upsideDown": draw.get("upsideDown", False), "span": draw["span"] or "(no span)", "site": draw.get("site", ""),
                       "cpuMicroseconds": draw["cycles"] / cycles * 1000.0, "elements": draw["elements"],
                       "sent": [name for bit, name in enumerate(PROFILE_DRAW_GROUPS) if draw["groups"] & (1 << bit)]}
                      for order, draw in enumerate(draws)]}


def profile_pictures(arguments):
    """Writes a capture's pictures of a frame's draws (--pictures) as PNG files, draw_0000.png on, with index.txt naming
    each draw's span, CPU time and the state it sent."""
    capture = read_profile_capture(arguments.capture)
    report = profile_report_data(capture)
    pictures = report["pictures"]
    if not pictures["count"]:
        fail(f"{arguments.capture} has no pictures: capture with `xodk profile capture --pictures`")
    folder = pathlib.Path(arguments.folder)
    folder.mkdir(parents=True, exist_ok=True)
    items = {item[0]: item for item in capture["pictures"]["items"]}
    lines = []
    for entry in pictures["draws"]:
        _, width, height, encoded = items[entry["picture"]]
        data = base64.b64decode(encoded)
        rows = []
        for row in range(height):
            line = bytearray()
            for pixel in struct.unpack_from(f"<{width}H", data, row * width * 2):
                line += bytes((((pixel >> 11) & 31) * 255 // 31, ((pixel >> 5) & 63) * 255 // 63, (pixel & 31) * 255 // 31))
            rows.append(bytes(line))
        if entry["upsideDown"]:
            rows.reverse()
        name = f"draw_{entry['draw']:04d}.png"
        write_png(folder / name, width, height, rows)
        lines.append(f"{name}: {width} x {height}, {entry['span']}, {entry['cpuMicroseconds']:.1f} us, {entry['elements']} indices or vertices"
                     + (f", sent {', '.join(entry['sent'])}" if entry["sent"] else ""))
    (folder / "index.txt").write_text("\n".join(lines) + "\n")
    say(f"{pictures['count']} pictures in {folder}")


def profile_cpu_summary(capture, span_intervals, threads):
    """The CPU samples (--samples): how many and at what rate, functions by self samples (where the processor was) and by
    total samples (on the stack), each thread's share, and for each span the functions its samples were in."""
    cpu = capture.get("cpuSamples")
    if not cpu or not cpu.get("samples"):
        return {"samples": 0}
    names, stacks, samples = capture["names"], cpu["stacks"], cpu["samples"]
    count = len(samples)
    self_counts, total_counts, thread_counts, by_span = {}, {}, {}, {}
    starts = {thread: sorted(intervals) for thread, intervals in span_intervals.items()}
    keys = {thread: [interval[0] for interval in intervals] for thread, intervals in starts.items()}
    for stamp, thread, stack_index in samples:
        stack = [names[index] for index in stacks[stack_index]]
        leaf = stack[0] if stack else "?"
        self_counts[leaf] = self_counts.get(leaf, 0) + 1
        # Each function once a sample, outermost first, so functions with equal counts list in call order on every run.
        for name in dict.fromkeys(reversed(stack)):
            total_counts[name] = total_counts.get(name, 0) + 1
        thread_counts[thread] = thread_counts.get(thread, 0) + 1
        # The innermost span open on the sample's thread at its time: the latest started one that has not ended.
        span = "(no span)"
        intervals = starts.get(thread, [])
        index = bisect.bisect_right(keys.get(thread, []), stamp) - 1
        while index >= 0 and index > len(intervals) - 400:
            started, ended, name = intervals[index]
            if started <= stamp <= ended:
                span = name
                break
            index -= 1
        entry = by_span.setdefault(span, {})
        entry[leaf] = entry.get(leaf, 0) + 1
    def ranked(counts, limit):
        return [{"function": name, "samples": samples_, "share": samples_ / count}
                for name, samples_ in sorted(counts.items(), key=lambda item: -item[1])[:limit]]

    # The main thread's call tree, outermost functions first: each function's samples with what it called (total) and in
    # itself (self), as milliseconds a frame (a sample stands for 1000 / HZ ms) and shares of the thread's samples.
    frame_threads_count = {}
    for event in capture["events"]:
        if PROFILE_EVENT_TYPES.get(event[3]) == "frame":
            frame_threads_count[event[2]] = frame_threads_count.get(event[2], 0) + 1
    main_thread = max(frame_threads_count, key=frame_threads_count.get) if frame_threads_count else None
    # Frames as the report counts them: from one frame's end to the next.
    frame_count = max(frame_threads_count.get(main_thread, 0) - 1, 1)
    # With code frames (captures since lines were recorded), each sample's frames with their lines.
    code_frames = profile_code_frames(capture)
    frame_stacks = cpu.get("frameStacks") if code_frames else None
    root = {"function": "all", "samples": 0, "self": 0, "children": {}, "lines": {}}
    for _, thread, stack_index in samples:
        if thread != main_thread:
            continue
        root["samples"] += 1
        node = root
        if frame_stacks:
            path = [(code_frames[index][0], code_frames[index][1]) for index in reversed(frame_stacks[stack_index])]
        else:
            path = [(names[index], "") for index in reversed(stacks[stack_index])]
        for name, location in path:
            node = node["children"].setdefault(name, {"function": name, "samples": 0, "self": 0, "children": {}, "lines": {}})
            node["samples"] += 1
            if location:
                node["lines"][location] = node["lines"].get(location, 0) + 1
        node["self"] += 1
    sample_milliseconds = 1000.0 / cpu.get("hz", 1000)
    level_counts = {}
    sample_levels = cpu.get("levels")
    if sample_levels and len(sample_levels) == len(samples):
        for level in sample_levels:
            name = PROFILE_SAMPLE_LEVELS[level] if 0 <= level < len(PROFILE_SAMPLE_LEVELS) else "?"
            level_counts[name] = level_counts.get(name, 0) + 1

    def tree(node, depth):
        children = sorted(node["children"].values(), key=lambda child: -child["samples"])
        made = {"function": node["function"], "totalMilliseconds": node["samples"] * sample_milliseconds / frame_count,
                "selfMilliseconds": node["self"] * sample_milliseconds / frame_count, "share": node["samples"] / max(root["samples"], 1),
                "children": [tree(child, depth + 1) for child in children if depth < 24 and child["samples"] / max(root["samples"], 1) >= 0.005]}
        if node["lines"]:
            # The lines of the function its samples were at (or called from), the most first.
            made["lines"] = [{"line": line, "milliseconds": count * sample_milliseconds / frame_count}
                             for line, count in sorted(node["lines"].items(), key=lambda item: -item[1])[:5]]
        return made

    # The lines: for each thread, the title's own lines its samples were in or called from (each sample counts for the
    # innermost line in the title's code), and the hottest lines anywhere (where the processor was).
    title_lines, hottest_lines, thread_samples = {}, {}, {}
    if frame_stacks:
        for _, thread, stack_index in samples:
            frames_ = [code_frames[index] for index in frame_stacks[stack_index]]
            thread_samples[thread] = thread_samples.get(thread, 0) + 1
            own = next((frame for frame in frames_ if frame[2] == TitleCode.OWN), None)
            if own:
                key = (thread, profile_frame_label(own))
                title_lines[key] = title_lines.get(key, 0) + 1
            if frames_:
                key = (thread, profile_frame_label(frames_[0]))
                hottest_lines[key] = hottest_lines.get(key, 0) + 1

    thread_names = profile_thread_names(capture)
    labels = {}

    def thread_name(thread):
        """The thread's name from NameThread, else its id; a name two threads share gets its id after it."""
        if thread not in labels:
            name = thread_names.get(thread)
            if name is None:
                labels[thread] = "main thread" if thread == main_thread else f"thread {thread:08x}"
            elif sum(1 for other in thread_names.values() if other == name) > 1:
                labels[thread] = f"{name} ({thread:08x})"
            else:
                labels[thread] = name
        return labels[thread]

    def lines(counts):
        return [{"line": line, "thread": thread_name(thread), "samples": number, "share": number / thread_samples[thread],
                 "milliseconds": number * sample_milliseconds / frame_count}
                for (thread, line), number in sorted(counts.items(), key=lambda item: -item[1])[:20]]
    return {"samples": count, "hz": cpu.get("hz", 0), "dropped": cpu.get("dropped", 0), "callTree": tree(root, 0),
            "levels": {name: {"samples": level_counts[name], "share": level_counts[name] / count}
                       for name in PROFILE_SAMPLE_LEVELS if name in level_counts},
            "titleLines": lines(title_lines), "hottestLines": lines(hottest_lines),
            "threads": {thread_name(thread): number for thread, number in sorted(thread_counts.items(), key=lambda item: -item[1])},
            "self": ranked(self_counts, 30), "total": ranked(total_counts, 30),
            "bySpan": {span: {"samples": sum(counts.values()), "functions": [{"function": name, "samples": number} for name, number in
                                                                             sorted(counts.items(), key=lambda item: -item[1])[:8]]}
                       for span, counts in sorted(by_span.items(), key=lambda item: -sum(item[1].values()))}}


def profile_block_summary(calls, thread_names):
    """The blocking waits (BLOCK_BEGIN and BLOCK_END): totals, by kind, by call site (with the call stack), by object
    and by thread, each with calls, total and longest wait."""
    if not calls:
        return {"count": 0}
    def entry():
        return {"calls": 0, "milliseconds": 0.0, "longest": 0.0}
    by_kind, by_site, by_object, by_thread = {}, {}, {}, {}
    for call in calls:
        wait = call["milliseconds"]
        for table, key in ((by_kind, call["kind"]), (by_thread, call["thread"]),
                           (by_object, (call["kind"], call["object"]))):
            item = table.setdefault(key, entry())
            item["calls"] += 1
            item["milliseconds"] += wait
            item["longest"] = max(item["longest"], wait)
        site = call.get("from") or "(no call stack)"
        item = by_site.setdefault(site, dict(entry(), site=site, stack=call.get("stack", [])))
        item["calls"] += 1
        item["milliseconds"] += wait
        item["longest"] = max(item["longest"], wait)
    def label(thread):
        return thread_names.get(thread) or f"thread {thread:08x}"
    return {
        "count": len(calls), "milliseconds": sum(call["milliseconds"] for call in calls),
        "longest": max(call["milliseconds"] for call in calls),
        "byKind": {name: by_kind[name] for name in PROFILE_BLOCK_KINDS if name in by_kind},
        "bySite": sorted(by_site.values(), key=lambda item: -item["milliseconds"])[:20],
        "byObject": [dict(kind=kind, object=f"0x{address:08x}" if address else "", **value) for (kind, address), value in
                     sorted(by_object.items(), key=lambda item: -item[1]["milliseconds"])[:20]],
        "byThread": [dict(thread=label(thread), **value) for thread, value in
                     sorted(by_thread.items(), key=lambda item: -item[1]["milliseconds"])],
    }


def profile_thread_labeler(capture, thread_names):
    """A thread's name for the report: NameThread's name (the id after it when two threads share one), the Idle thread's
    when it is the first thread of the debugger's table, else the main thread or the thread's address."""
    frame_threads = {}
    for event in capture.get("events") or []:
        if PROFILE_EVENT_TYPES.get(event[3]) == "frame":
            frame_threads[event[2]] = frame_threads.get(event[2], 0) + 1
    main_thread = max(frame_threads, key=frame_threads.get) if frame_threads else None
    idle_thread = None
    thread_table = capture.get("threads") or []
    if thread_table and isinstance(thread_table[0], list) and len(thread_table[0]) >= 6:
        idle_thread = thread_table[0][0]
    labels = {}

    def label(thread):
        if thread not in labels:
            name = thread_names.get(thread)
            placeholder = f"thread {thread:08x}"
            if thread == idle_thread and (name is None or name == placeholder):
                labels[thread] = "idle"
            elif name is None:
                labels[thread] = "main thread" if thread == main_thread else placeholder
            elif sum(1 for other in thread_names.values() if other == name) > 1:
                labels[thread] = f"{name} ({thread:08x})"
            else:
                labels[thread] = name
        return labels[thread]

    return label


def profile_switch_summary(capture, cycles, thread_names):
    """The thread switch records (contract C4b): CPU time by thread over the capture's event window, who took over from
    whom (a switch with the old thread left ready), and the time each thread spent ready but not running."""
    switches = capture.get("switches") or []
    events = capture.get("events") or []
    if not switches or not events:
        return None
    start, end = events[0][1], events[-1][1]
    if end <= start:
        return None
    label = profile_thread_labeler(capture, thread_names)
    cpu_cycles, ready_cycles, ready_since, preemptions = {}, {}, {}, {}
    previous_time, previous_new, previous_pair = None, None, None
    for entry in switches:
        if len(entry) < 4:
            continue
        time_, old, new, old_state = entry[0], entry[1], entry[2], entry[3]
        if previous_new is not None and time_ > previous_time:
            first, last = max(previous_time, start), min(time_, end)
            if last > first:
                cpu_cycles[previous_new] = cpu_cycles.get(previous_new, 0) + (last - first)
                if previous_pair is not None:
                    preemptions[previous_pair]["milliseconds"] += (last - first) / cycles
        if time_ > end:
            break
        if old_state == 1:
            ready_since.setdefault(old, time_)
        else:
            ready_since.pop(old, None)
        if start <= time_ <= end and old_state == 1 and old != new:
            key = (old, new)
            item = preemptions.setdefault(key, {"from": label(old), "to": label(new), "count": 0, "milliseconds": 0.0})
            item["count"] += 1
            previous_pair = key
        else:
            previous_pair = None
        if new in ready_since:
            first, last = max(ready_since.pop(new), start), min(time_, end)
            if last > first:
                ready_cycles[new] = ready_cycles.get(new, 0) + (last - first)
        previous_time, previous_new = time_, new
    if previous_new is not None and end > previous_time:
        first, last = max(previous_time, start), end
        if last > first:
            cpu_cycles[previous_new] = cpu_cycles.get(previous_new, 0) + (last - first)
            if previous_pair is not None:
                preemptions[previous_pair]["milliseconds"] += (last - first) / cycles
    for thread, since in ready_since.items():
        first, last = max(since, start), end
        if last > first:
            ready_cycles[thread] = ready_cycles.get(thread, 0) + (last - first)
    window = end - start
    return {
        "count": len(switches),
        "cpu": [{"thread": label(thread), "milliseconds": value / cycles, "share": value / window}
                for thread, value in sorted(cpu_cycles.items(), key=lambda item: -item[1]) if value > 0],
        "preemptions": sorted(preemptions.values(), key=lambda item: (-item["count"], -item["milliseconds"])),
        "ready": [{"thread": label(thread), "milliseconds": value / cycles}
                  for thread, value in sorted(ready_cycles.items(), key=lambda item: -item[1]) if value > 0],
    }


def profile_adjust_span_counters(scope_counters, scope_spans, switches):
    """With switch records carrying counter snapshots: subtracts the other threads' counts during the time each scope
    span's thread was not running. Returns the corrected per-span totals and how many spans had counts subtracted."""
    if not scope_spans or not switches or not any(len(entry) >= 7 for entry in switches):
        return scope_counters, 0
    runs = []
    for first, second in zip(switches, switches[1:]):
        if len(first) >= 7 and len(second) >= 7 and second[0] > first[0]:
            runs.append((first[2], first[0], second[0],
                         [(second[5] - first[5]) & 0xFFFFFFFF, (second[6] - first[6]) & 0xFFFFFFFF]))
    corrected, adjusted = {}, 0
    for span in scope_spans:
        values = [float(span["counters"][0]), float(span["counters"][1])]
        touched = False
        for thread, started, ended, delta in runs:
            if thread == span["thread"]:
                continue
            overlap = min(span["end"], ended) - max(span["start"], started)
            if overlap <= 0:
                continue
            fraction = 1.0 if started >= span["start"] and ended <= span["end"] else overlap / (ended - started)
            values[0] -= delta[0] * fraction
            values[1] -= delta[1] * fraction
            touched = True
        if touched:
            adjusted += 1
        item = corrected.setdefault(span["name"], {"calls": 0, "total": [0.0, 0.0]})
        item["calls"] += 1
        item["total"][0] += max(0.0, values[0])
        item["total"][1] += max(0.0, values[1])
    for item in corrected.values():
        item["total"] = [int(round(item["total"][0])), int(round(item["total"][1]))]
    return corrected, adjusted


def profile_counter_summary(capture, frame_counters, scope_counters):
    """The hardware counters (--counters): totals, readable rates, per-function self and total from the samples' deltas,
    and the per-frame and per-span totals the recorder's FRAME_COUNTERS and SCOPE_COUNTERS events hold."""
    cpu = capture.get("cpuSamples") or {}
    sample_counters = cpu.get("counters")
    pmc = capture.get("pmc")
    if not sample_counters and not pmc:
        return None
    events = list(sample_counters["events"]) if sample_counters else list(pmc["events"])
    functions = []
    if sample_counters:
        deltas = sample_counters.get("deltas") or []
        samples = cpu.get("samples") or []
        stacks = cpu.get("stacks") or []
        names = capture.get("names") or []
        totals = [sum(delta[0] for delta in deltas), sum(delta[1] for delta in deltas)]
        cycles_per_second = capture.get("cyclesPerSecond") or 1
        seconds = (samples[-1][0] - samples[0][0]) / cycles_per_second if len(samples) > 1 and cycles_per_second else 0.0
        hz = cpu.get("hz") or 1000
        self_counters, total_counters, self_samples, total_samples = {}, {}, {}, {}
        for index, (time_, thread, stack_index) in enumerate(samples):
            if index >= len(deltas) or stack_index < 0 or stack_index >= len(stacks):
                continue
            stack = [names[entry] if 0 <= entry < len(names) else "?" for entry in stacks[stack_index]]
            if not stack:
                continue
            pair = self_counters.setdefault(stack[0], [0, 0])
            pair[0] += deltas[index][0]
            pair[1] += deltas[index][1]
            self_samples[stack[0]] = self_samples.get(stack[0], 0) + 1
            for name in dict.fromkeys(reversed(stack)):
                pair = total_counters.setdefault(name, [0, 0])
                pair[0] += deltas[index][0]
                pair[1] += deltas[index][1]
                total_samples[name] = total_samples.get(name, 0) + 1
        for function in dict.fromkeys(list(total_counters) + list(self_counters)):
            functions.append({"function": function, "self": self_counters.get(function, [0, 0]),
                              "total": total_counters.get(function, [0, 0]),
                              "selfMilliseconds": self_samples.get(function, 0) * 1000.0 / hz,
                              "totalMilliseconds": total_samples.get(function, 0) * 1000.0 / hz})
        functions.sort(key=lambda entry: -sum(entry["total"]))
        functions = functions[:30]
    else:
        totals = list(pmc.get("totals", [0, 0]))
        seconds = float(pmc.get("seconds", 0.0))
    summary = {"events": events, "totals": totals, "seconds": seconds,
               "perSecond": [totals[0] / seconds if seconds > 0 else 0.0, totals[1] / seconds if seconds > 0 else 0.0],
               "functions": functions}
    if "INST_RETIRED" in events:
        inst = events.index("INST_RETIRED")
        other = 1 - inst
        summary["rates"] = {"unit": "per 1000 instructions", "event": events[other],
                            "value": totals[other] / totals[inst] * 1000.0 if totals[inst] else None}
    else:
        milliseconds = seconds * 1000.0
        summary["rates"] = {"unit": "per millisecond",
                            "values": {events[0]: totals[0] / milliseconds if milliseconds else 0.0,
                                       events[1]: totals[1] / milliseconds if milliseconds else 0.0}}
    if frame_counters:
        values = [fields for _, fields in frame_counters]
        summary["frames"] = {"count": len(values),
                             "average": [sum(value[0] for value in values) / len(values), sum(value[1] for value in values) / len(values)],
                             "highest": [max(value[0] for value in values), max(value[1] for value in values)]}
    if scope_counters:
        summary["spans"] = {name: {"calls": entry["calls"], "total": entry["total"],
                                   "average": [entry["total"][0] / entry["calls"], entry["total"][1] / entry["calls"]]}
                            for name, entry in sorted(scope_counters.items(), key=lambda item: -sum(item[1]["total"]))}
    return summary


def profile_code_frames(capture):
    """The capture's code frames as (function, "file:line", kind) tuples (TitleCode.describe's form)."""
    names = capture["names"]
    return [(names[function], names[location], kind) for function, location, kind in capture.get("codeFrames") or []]


def profile_frame_label(frame):
    return f"{frame[0]} ({frame[1]})" if frame[1] else frame[0]


def profile_stack_labels(frames, limit=12):
    """A stack for people, innermost first: from the first frame outside the C and C++ libraries, the runtime and the
    profiler (the allocator, the file layer) outwards."""
    start = next((index for index, frame in enumerate(frames) if frame[2] != TitleCode.LIBRARY), 0)
    return [profile_frame_label(frame) for frame in frames[start:start + limit] if not frame[0].startswith("(deeper")]


def profile_audio_summary(count_series, marks):
    """The audio hardware's figures from the per-frame COUNT events: hardware voices in use out of the total,
    streams' buffered milliseconds, the DSP's load when the hardware exposed it, and the marks of streams running dry."""
    voices = count_series.get("audio voices in use", [])
    totals = count_series.get("audio voices total", [])
    buffered = count_series.get("audio stream buffered ms", [])
    dsp = count_series.get("audio dsp load", [])
    dry = marks.get("audio stream dry", 0)
    if not voices and not totals and not buffered and not dsp and not dry:
        return None

    def describe(values):
        if not values:
            return None
        return {"min": min(values), "max": max(values), "average": sum(values) / len(values), "last": values[-1], "samples": len(values)}
    return {"voicesInUse": describe(voices), "voicesTotal": max(totals) if totals else None,
            "streamBufferedMilliseconds": describe(buffered), "dryMarks": dry, "dspLoadPermille": describe(dsp)}


def profile_memory_map(capture, snapshots, cycles, first_time):
    """The memory map at the latest memory snapshot: the title's image, C heap, profiler and GPU heap, the
    free-block histograms, and from OXOS-MEMORY? the kernel, extensions and the rest of the 64 MB (or, without memory=1,
    one computed 'kernel and extensions' block). With two or more snapshots, change holds the first to last deltas."""
    memory_snapshots = capture.get("memorySnapshots") or []
    if not memory_snapshots:
        return None
    resources_by_snapshot = {}
    for snapshot in snapshots:
        resources_by_snapshot.setdefault(snapshot.get("snapshot", 0), []).extend(snapshot["resources"])
    oxos = capture.get("oxosMemory")
    page = 4096
    entries = []
    for memory in memory_snapshots:
        resources = resources_by_snapshot.get(memory["snapshot"], [])
        kinds = {}
        for resource in resources:
            entry = kinds.setdefault(resource["kind"], {"count": 0, "bytes": 0})
            entry["count"] += 1
            entry["bytes"] += resource["bytes"]
        blocks = []
        if oxos:
            for label, key in (("free", "free"), ("kernel", "kernel"), ("extensions", "extensions"), ("extension rings", "extension_rings"),
                               ("title image", "image"), ("virtual memory", "virtual"), ("title page tables", "title_pagetables"),
                               ("GPU memory", "contiguous"), ("unlisted", "unlisted")):
                if key in oxos and oxos[key] * page > 0:
                    blocks.append({"name": label, "bytes": oxos[key] * page})
            kernel_and_extensions = (oxos.get("kernel", 0) + oxos.get("extensions", 0) + oxos.get("extension_rings", 0)) * page
        else:
            image, heap = memory["titleImageBytes"], memory["heapUsedBytes"]
            profiler = min(memory["profilerBytes"], heap)
            gpu, free, total = memory["gpuHeapReservedBytes"], memory["freeMemoryBytes"], memory["totalMemoryBytes"]
            other = max(0, total - free - image - heap - gpu)
            for label, bytes_ in (("free", free), ("title image", image), ("heap used", max(0, heap - profiler)), ("profiler", profiler),
                                  ("GPU memory", gpu), ("kernel and extensions", other)):
                if bytes_ > 0:
                    blocks.append({"name": label, "bytes": bytes_})
            kernel_and_extensions = other
        entry = {
            "snapshot": memory["snapshot"], "frame": memory["frame"], "at": max(0.0, (memory["time"] - first_time) / cycles),
            "totalBytes": memory["totalMemoryBytes"], "freeBytes": memory["freeMemoryBytes"],
            "kernelAndExtensionsBytes": kernel_and_extensions, "titleImageBytes": memory["titleImageBytes"],
            "heapUsedBytes": memory["heapUsedBytes"], "heapFreeBytes": memory["heapFreeBytes"],
            "heapLargestFreeBytes": memory["heapLargestFreeBytes"], "heapFreeBlocks": memory["heapFreeBlocks"],
            "gpuHeapUsedBytes": memory["gpuHeapUsedBytes"], "gpuHeapReservedBytes": memory["gpuHeapReservedBytes"],
            "gpuHeapLargestFreeBytes": memory["gpuHeapLargestFreeBytes"], "gpuHeapAllocations": memory["gpuHeapAllocations"],
            "gpuHeapRegions": memory["gpuHeapRegions"], "profilerBytes": memory["profilerBytes"],
            "resourcesByKind": kinds, "blocks": blocks,
            "fragmentation": {
                "heap": {"histogram": memory["heapHistogram"], "largestBytes": memory["heapLargestFreeBytes"],
                         "freeBlocks": memory["heapFreeBlocks"], "bounds": list(MEMORY_BUCKET_LABELS)},
                "gpu": {"histogram": memory["gpuHistogram"], "largestBytes": memory["gpuHeapLargestFreeBytes"],
                        "freeBlocks": sum(memory["gpuHistogram"]), "bounds": list(MEMORY_BUCKET_LABELS)}},
            "oxos": oxos,
        }
        entries.append(entry)
    latest = entries[-1]
    if len(entries) > 1:
        first = entries[0]
        keys = ("titleImageBytes", "heapUsedBytes", "heapFreeBytes", "gpuHeapUsedBytes", "gpuHeapReservedBytes", "profilerBytes", "freeBytes")
        first_blocks = {block["name"]: block["bytes"] for block in first["blocks"]}
        last_blocks = {block["name"]: block["bytes"] for block in latest["blocks"]}
        latest["change"] = {
            "fromAt": first["at"], "toAt": latest["at"],
            "details": {key: latest[key] - first[key] for key in keys},
            "blocks": {name: last_blocks.get(name, 0) - first_blocks.get(name, 0) for name in sorted(set(first_blocks) | set(last_blocks))},
        }
    return latest


def profile_resource_diff(before, after):
    """Resources added, removed and grown between two resource lists: grouped by kind and GL name, bytes summed."""
    def group(resources):
        groups = {}
        for resource in resources:
            key = (resource["kind"], resource["name"])
            item = groups.setdefault(key, {"kind": resource["kind"], "name": resource["name"], "bytes": 0, "count": 0})
            item["bytes"] += resource["bytes"]
            item["count"] += 1
        return groups
    first, second = group(before), group(after)
    added = [dict(item) for key, item in second.items() if key not in first]
    removed = [dict(item) for key, item in first.items() if key not in second]
    grown = []
    for key in first.keys() & second.keys():
        old, new = first[key], second[key]
        if new["bytes"] > old["bytes"]:
            grown.append({"kind": new["kind"], "name": new["name"], "fromBytes": old["bytes"], "toBytes": new["bytes"],
                          "deltaBytes": new["bytes"] - old["bytes"]})
    added.sort(key=lambda item: -item["bytes"])
    removed.sort(key=lambda item: -item["bytes"])
    grown.sort(key=lambda item: -item["deltaBytes"])
    return {"added": added, "removed": removed, "grown": grown,
            "addedBytes": sum(item["bytes"] for item in added), "removedBytes": sum(item["bytes"] for item in removed),
            "grownBytes": sum(item["deltaBytes"] for item in grown)}


def profile_snapshot_diff(snapshots):
    """Resources added, removed and grown between the first and last resource snapshot of a capture."""
    if len(snapshots) < 2:
        return None
    return {"fromAt": snapshots[0]["at"], "toAt": snapshots[-1]["at"],
            "resources": profile_resource_diff(snapshots[0]["resources"], snapshots[-1]["resources"])}


def profile_allocation_summary(capture, code_frames, frames, count_series=None):
    """The allocations: how many were made while recording, the outstanding ones (--allocations) by where they were
    allocated, and the churn: allocations, frees and bytes a frame, with bySite from the --allocations call-site table."""
    allocations = capture.get("allocations")
    series = count_series or {}
    alloc_values = series.get("allocations a frame", [])
    free_values = series.get("frees a frame", [])
    allocated_bytes = series.get("allocated bytes a frame", [])
    freed_bytes = series.get("freed bytes a frame", [])
    churn = None
    if allocations or alloc_values or free_values or allocated_bytes or freed_bytes:
        churn_frames = len(alloc_values) or len(free_values) or len(allocated_bytes) or len(freed_bytes) or frames
        churn = {"frames": churn_frames, "allocations": sum(alloc_values), "frees": sum(free_values),
                 "bytesAllocated": sum(allocated_bytes), "bytesFreed": sum(freed_bytes),
                 "perFrame": {"allocations": sum(alloc_values) / churn_frames if churn_frames else 0.0,
                              "frees": sum(free_values) / churn_frames if churn_frames else 0.0,
                              "bytesAllocated": sum(allocated_bytes) / churn_frames if churn_frames else 0.0,
                              "bytesFreed": sum(freed_bytes) / churn_frames if churn_frames else 0.0},
                 "bySite": []}
    if not allocations:
        result = {"made": 0, "outstanding": 0}
        if churn:
            result["churn"] = churn
        return result
    call_stacks = capture.get("callStacks") or []
    sites = {}
    for held_bytes, frame, stack in allocations["outstanding"]:
        frames_ = [code_frames[index] for index in call_stacks[stack]] if stack < len(call_stacks) else []
        site = profile_site_label(frames_) if frames_ else "?"
        entry = sites.setdefault(site, {"site": site, "count": 0, "bytes": 0, "firstFrame": frame, "lastFrame": frame,
                                        "stack": profile_stack_labels(frames_)})
        entry["count"] += 1
        entry["bytes"] += held_bytes
        entry["firstFrame"] = min(entry["firstFrame"], frame)
        entry["lastFrame"] = max(entry["lastFrame"], frame)
    held_bytes = sum(entry[0] for entry in allocations["outstanding"])
    result = {"made": allocations["made"], "perFrame": allocations["made"] / frames, "bytesMade": allocations["bytesMade"],
              "outstanding": len(allocations["outstanding"]), "outstandingBytes": held_bytes, "untracked": allocations["untracked"],
              "records": allocations["records"], "bySite": sorted(sites.values(), key=lambda entry: -entry["bytes"])[:30]}
    if churn is not None:
        churn_sites = {}
        for alloc_count, alloc_bytes, free_count, freed_bytes_, stack in allocations.get("churn", []):
            frames_ = [code_frames[index] for index in call_stacks[stack]] if stack < len(call_stacks) else []
            site = profile_site_label(frames_) if frames_ else "?"
            entry = churn_sites.setdefault(site, {"site": site, "allocations": 0, "bytes": 0, "frees": 0, "freedBytes": 0,
                                                  "stack": profile_stack_labels(frames_)})
            entry["allocations"] += alloc_count
            entry["bytes"] += alloc_bytes
            entry["frees"] += free_count
            entry["freedBytes"] += freed_bytes_
        churn["bySite"] = sorted(churn_sites.values(), key=lambda entry: -entry["bytes"])[:30]
        result["churn"] = churn
    return result


def profile_path_device(path):
    """A file path's device: disc (D: or a CD-ROM device), hard disk (C:, E:, F:, G: and hard disk device paths),
    cache (X:, Y:, Z: and partitions 3 to 5), or other."""
    upper = path.upper()
    if upper.startswith("D:") or upper.startswith("\\DEVICE\\CDROM"):
        return "disc"
    if upper.startswith(("X:", "Y:", "Z:")):
        return "cache"
    if upper.startswith(("C:", "E:", "F:", "G:")):
        return "hard disk"
    if upper.startswith("\\DEVICE\\HARDDISK"):
        partition = re.search(r"PARTITION(\d+)", upper)
        if partition and 3 <= int(partition.group(1)) <= 5:
            return "cache"
        return "hard disk"
    return "other"


def profile_file_summary(calls):
    """File calls by path and device (opens, reads and writes with their bytes and time, throughput, seeks, seek
    distances within a file when the recorder gave the positions, failures), the totals, and the slowest calls."""
    if not calls:
        return {"calls": 0}
    paths = {}
    positions = {}

    def path_entry(path):
        return paths.setdefault(path, {"opens": 0, "reads": 0, "readBytes": 0, "writes": 0, "writtenBytes": 0, "seeks": 0,
                                       "failed": 0, "milliseconds": 0.0, "readMilliseconds": 0.0, "writeMilliseconds": 0.0,
                                       "seekDistanceBytes": 0, "largestSeekBytes": 0, "device": profile_path_device(path)})
    for call in calls:
        entry = path_entry(call["path"])
        entry["milliseconds"] += call["milliseconds"]
        if call["bytes"] < 0:
            entry["failed"] += 1
        if call["operation"] == "open":
            entry["opens"] += 1
        elif call["operation"] == "read":
            entry["reads"] += 1
            entry["readBytes"] += max(call["bytes"], 0)
            entry["readMilliseconds"] += call["milliseconds"]
        elif call["operation"] == "write":
            entry["writes"] += 1
            entry["writtenBytes"] += max(call["bytes"], 0)
            entry["writeMilliseconds"] += call["milliseconds"]
        elif call["operation"] == "seek":
            entry["seeks"] += 1
    # Seek distances within a file: from the previous position after the last call to this call's start (or new
    # position for a seek), when the recorder gave the positions (FILE_OFFSET).
    for call in sorted(calls, key=lambda item: item["at"]):
        path = call["path"]
        entry = paths[path]
        previous = positions.get(path)
        offset = call.get("offset")
        distance = None
        if call["operation"] == "open":
            positions[path] = offset if isinstance(offset, int) and offset >= 0 else 0
        elif isinstance(offset, int) and offset >= 0:
            if call["operation"] in ("read", "write"):
                moved = max(call["bytes"], 0)
                start = max(0, offset - moved) if call["bytes"] >= 0 else offset
                if previous is not None:
                    distance = abs(start - previous)
                positions[path] = offset
            elif call["operation"] == "seek":
                if previous is not None:
                    distance = abs(offset - previous)
                positions[path] = offset
        elif call["operation"] == "seek" and call["bytes"] >= 0:
            if previous is not None:
                distance = abs(call["bytes"] - previous)
            positions[path] = call["bytes"]
        if distance is not None:
            call["seekDistanceBytes"] = distance
            entry["seekDistanceBytes"] += distance
            entry["largestSeekBytes"] = max(entry["largestSeekBytes"], distance)
    for entry in paths.values():
        if entry["readMilliseconds"] > 0:
            entry["readBytesPerSecond"] = entry["readBytes"] / entry["readMilliseconds"] * 1000.0
        if entry["writeMilliseconds"] > 0:
            entry["writeBytesPerSecond"] = entry["writtenBytes"] / entry["writeMilliseconds"] * 1000.0
    devices = {}
    for entry in paths.values():
        device = devices.setdefault(entry["device"], {"paths": 0, "calls": 0, "milliseconds": 0.0, "readBytes": 0,
                                                      "writtenBytes": 0, "seeks": 0, "seekDistanceBytes": 0, "failed": 0})
        device["paths"] += 1
        device["calls"] += entry["opens"] + entry["reads"] + entry["writes"] + entry["seeks"]
        for key in ("milliseconds", "readBytes", "writtenBytes", "seeks", "seekDistanceBytes", "failed"):
            device[key] += entry[key]
    sites = {}
    for call in calls:
        if "from" not in call:
            continue
        entry = sites.setdefault(call["from"], {"calls": 0, "milliseconds": 0.0, "bytes": 0, "paths": set(), "stack": call["stack"]})
        entry["calls"] += 1
        entry["milliseconds"] += call["milliseconds"]
        entry["bytes"] += max(call["bytes"], 0) if call["operation"] in ("read", "write") else 0
        entry["paths"].add(call["path"])
    return {"calls": len(calls), "milliseconds": sum(call["milliseconds"] for call in calls),
            "readBytes": sum(entry["readBytes"] for entry in paths.values()), "writtenBytes": sum(entry["writtenBytes"] for entry in paths.values()),
            "seekDistanceBytes": sum(entry["seekDistanceBytes"] for entry in paths.values()),
            "byDevice": dict(sorted(devices.items(), key=lambda item: -item[1]["milliseconds"])),
            "byPath": dict(sorted(paths.items(), key=lambda item: -item[1]["milliseconds"])),
            # Where the calls were made: the title's line that made them (else the SDK's), with the stack above the call.
            "bySite": [{"site": site, "calls": entry["calls"], "milliseconds": entry["milliseconds"], "bytes": entry["bytes"],
                        "paths": sorted(entry["paths"]), "stack": entry["stack"]}
                       for site, entry in sorted(sites.items(), key=lambda item: -item[1]["milliseconds"])][:20],
            "slowest": sorted(calls, key=lambda call: -call["milliseconds"])[:20]}


def profile_format_name(code):
    """A resource's GL format or buffer usage by name; empty for none."""
    return "" if code == 0 else PROFILE_FORMATS.get(code, f"0x{code:04X}")


def profile_memory_summary(counters):
    """Memory over the capture from the counters: the least free memory, and the most the heap, the GPU heap, the staging
    ring and the push buffer took (the high-water marks)."""
    def value(name, which):
        return counters[name][which] if name in counters else None
    return {"freeMemoryLowest": value("free memory", "lowest"), "heapUsedHighest": value("heap used", "highest"),
            "gpuHeapUsedHighest": value("GPU heap used", "highest"), "gpuHeapRegionsHighest": value("GPU heap regions", "highest"),
            "stagingBytesAFrameHighest": value("staging bytes a frame", "highest"),
            "pushBufferBytesAFrameHighest": value("push buffer bytes a frame", "highest")}


def profile_resource_summary(snapshots):
    """The last resource inventory of each owner: totals by kind, and the largest resources."""
    latest = {}
    for snapshot in snapshots:
        latest[snapshot["owner"]] = snapshot
    resources = [resource for snapshot in latest.values() for resource in snapshot["resources"]]
    if not resources:
        return {"count": 0}
    kinds = {}
    for resource in resources:
        entry = kinds.setdefault(resource["kind"], {"count": 0, "bytes": 0})
        entry["count"] += 1
        entry["bytes"] += resource["bytes"]
    return {"count": len(resources), "bytes": sum(resource["bytes"] for resource in resources),
            "at": max(snapshot["at"] for snapshot in latest.values()),
            "byKind": dict(sorted(kinds.items(), key=lambda item: -item[1]["bytes"])),
            "largest": sorted(resources, key=lambda resource: -resource["bytes"])[:30]}


def profile_typical_draw_times(measured_draws, gpu_passes):
    """Sets typicalGpuNanoseconds on the measured frame's draws whose GPU pass runs faster on the other frames.

    The frame measured draw by draw is slowed by the measurement, so a draw's time in it can exceed what its whole pass
    takes on every other frame. Where the draws of a span add up to more than the span's GPU pass takes on a typical
    frame (the median of the pass over the capture), each of those draws is scaled down by the same factor. A finding's
    cost uses the typical time; gpuNanoseconds stays as measured."""
    totals, frames_seen = {}, {}
    for draw in measured_draws:
        totals[draw["span"]] = totals.get(draw["span"], 0.0) + draw["gpuNanoseconds"] / 1e6
        frames_seen.setdefault(draw["span"], set()).add(draw.get("frame"))
    for span, total in totals.items():
        values = sorted((gpu_passes.get(span) or {}).get("values") or [])
        measured = total / max(len(frames_seen[span]), 1)
        if len(values) < 4 or measured <= 0:
            continue
        typical = (values[(len(values) - 1) // 2] + values[len(values) // 2]) / 2
        if typical >= measured * 0.9:
            continue
        for draw in measured_draws:
            if draw["span"] == span:
                draw["typicalGpuNanoseconds"] = draw["gpuNanoseconds"] * typical / measured


def profile_draw_cost_ms(draw):
    """A measured draw's GPU time for a finding's cost: its typical time when the measured frame ran it slower."""
    return draw.get("typicalGpuNanoseconds", draw.get("gpuNanoseconds", 0)) / 1e6


def profile_captured_frame(draws, cycles, screen_pixels, unmeasured=None, frame_draws=None):
    """The frame captured draw by draw (--frame): each draw's GPU time (from the end of the draw before) and the pixels it
    wrote, the costliest first, and the frame's overdraw (pixels written over the screen's). unmeasured: counts of draws
    left unmeasured by cause; a measured draw whose GPU time includes unmeasured draws before it is flagged."""
    unmeasured_total = sum(unmeasured.values()) if unmeasured else 0
    if not draws and unmeasured is None:
        return {"draws": 0}
    gpu = sum(draw["gpuNanoseconds"] for draw in draws) / 1e6
    pixels = sum(draw["pixels"] for draw in draws)
    listed = []
    for index, draw in enumerate(draws):
        entry = {"draw": index, "span": draw["span"] or "(no span)", "site": draw.get("site", ""),
                 "gpuMilliseconds": draw["gpuNanoseconds"] / 1e6, "pixels": draw["pixels"],
                 "cpuMicroseconds": draw["cycles"] / cycles * 1000.0, "elements": draw["elements"],
                 "sent": [name for bit, name in enumerate(PROFILE_DRAW_GROUPS) if draw["groups"] & (1 << bit)]}
        if draw.get("includesUnmeasured"):
            entry["includesUnmeasured"] = True
        if "typicalGpuNanoseconds" in draw:
            entry["typicalGpuMilliseconds"] = draw["typicalGpuNanoseconds"] / 1e6
        listed.append(entry)
    spans, sites = {}, {}
    for entry in listed:
        for table, key in ((spans, entry["span"]), (sites, entry["site"])):
            group = table.setdefault(key, {"draws": 0, "gpuMilliseconds": 0.0, "pixels": 0})
            group["draws"] += 1
            group["gpuMilliseconds"] += entry["gpuMilliseconds"]
            group["pixels"] += entry["pixels"]
    result = {"draws": len(draws), "gpuMilliseconds": gpu, "pixels": pixels, "screenPixels": screen_pixels,
              "typicalGpuMilliseconds": sum(profile_draw_cost_ms(draw) for draw in draws),
              "overdraw": pixels / screen_pixels if screen_pixels else 0.0,
              "bySpan": dict(sorted(spans.items(), key=lambda item: -item[1]["gpuMilliseconds"])),
              "bySite": [dict(site=site, **entry) for site, entry in sorted(sites.items(), key=lambda item: -item[1]["gpuMilliseconds"])],
              "costliest": sorted(listed, key=lambda entry: (-entry["gpuMilliseconds"], -entry["pixels"]))[:20], "inOrder": listed}
    if unmeasured is not None:
        result["unmeasured"] = {cause: int(unmeasured.get(cause, 0)) for cause in PROFILE_UNMEASURED_CAUSES}
        result["totalDraws"] = len(draws) + unmeasured_total
    return result


def profile_unpack64(value):
    """A 64-bit packed event value as the capture keeps it: one number, or its low and high 32-bit halves."""
    if isinstance(value, list):
        return (int(value[0]) & 0xFFFFFFFF) | ((int(value[1]) & 0xFFFFFFFF) << 32)
    return int(value) & 0xFFFFFFFFFFFFFFFF


def profile_bits(value, count=32):
    return [index for index in range(count) if (value >> index) & 1]


def profile_decode_combiner_setup(setup, stage_count, value):
    """The PIPELINE_COMBINERS record as the report names its fields (profile.hpp EventType::PIPELINE_COMBINERS)."""
    packed = profile_unpack64(value)
    dead = packed & 0xFF
    copy = (packed >> 8) & 0xFF
    reads = (packed >> 16) & 0xF
    enabled = (packed >> 20) & 0xF
    constants = (packed >> 24) & 0xFFFF
    final_inputs = (packed >> 40) & 0xFF
    flags = (packed >> 48) & 0x7
    shader_reads = (packed >> 51) & 0xF
    return {"setup": setup, "stages": stage_count, "deadStages": profile_bits(dead, stage_count),
            "copyOnlyStages": profile_bits(copy, stage_count), "readsTextureUnits": profile_bits(reads, 4),
            "enabledTextureUnits": profile_bits(enabled, 4), "shaderReadTextureUnits": profile_bits(shader_reads, 4),
            "constantsRead": [[stage, constant] for stage in range(stage_count) for constant in range(2)
                              if (constants >> (stage * 2 + constant)) & 1],
            "finalInputs": [letter for index, letter in enumerate("ABCDEFG") if (final_inputs >> index) & 1],
            "readsFog": bool(flags & 1), "readsSecondary": bool(flags & 2), "perStageConstants": bool(flags & 4)}


def profile_decode_program(serial, slots, value):
    """The PIPELINE_PROGRAM record (profile.hpp EventType::PIPELINE_PROGRAM)."""
    packed = int(value) if not isinstance(value, list) else profile_unpack64(value)
    kind = packed & 0x3
    attributes = (packed >> 2) & 0xFFFF
    outputs = (packed >> 18) & 0xFFFF
    return {"serial": serial, "slots": slots, "kind": PROFILE_PROGRAM_KINDS[kind] if kind < len(PROFILE_PROGRAM_KINDS) else "?",
            "attributesRead": profile_bits(attributes, 16),
            "outputsWritten": [PROFILE_PROGRAM_OUTPUTS.get(index, f"output {index}") if index in PROFILE_PROGRAM_OUTPUTS else index
                               for index in profile_bits(outputs, 16)],
            "constantsRead": (packed >> 34) & 0xFF}


def profile_decode_draw_pipeline(setup, value, extra):
    """The DRAW_PIPELINE record (profile.hpp EventType::DRAW_PIPELINE)."""
    packed = int(value) if not isinstance(value, list) else profile_unpack64(value)
    flags = (packed >> 32) & 0xFF
    depth = (packed >> 24) & 0xFF
    primitive = extra & 0xF
    source = (extra >> 5) & 0x3
    reasons = []
    if not (depth & 1):
        if depth & 2:
            reasons.append("stencil fail operation")
        if depth & 4:
            reasons.append("16-bit depth")
        if depth & 8:
            reasons.append("title turned it off")
    return {"setup": setup, "primitive": PROFILE_DRAW_PRIMITIVES[primitive] if primitive < len(PROFILE_DRAW_PRIMITIVES) else "?",
            "indexed": bool(extra & 0x10), "vertexSource": PROFILE_VERTEX_SOURCES[source], "program": bool(extra & 0x80),
            "programSerial": packed & 0xFFFF, "lights": (extra >> 8) & 0xF, "textureShader": bool(extra & 0x1000),
            "vertexBytes": (packed >> 16) & 0xFF, "depthCulling": bool(depth & 1), "depthCullingOff": reasons,
            "blend": bool(flags & 1), "alphaTest": bool(flags & 2), "depthWrite": bool(flags & 4), "stencil": bool(flags & 8),
            "colorWriteMask": (flags >> 4) & 0xF, "depthAlwaysWrite": bool(extra & 0x2000)}


def profile_decode_target(target, value):
    """The TARGET record (profile.hpp EventType::TARGET): one render target's facts."""
    packed = profile_unpack64(value)
    samples_code = (packed >> 24) & 0x3
    color_code = (packed >> 26) & 0xF
    depth_code = (packed >> 30) & 0x7
    depth_source = (packed >> 40) & 0x7
    flags = (packed >> 33) & 0x7F
    tiled = bool(flags & 0x20)
    compressed = bool(flags & 0x40)
    return {"target": target, "width": packed & 0xFFF, "height": (packed >> 12) & 0xFFF,
            "samples": (1, 2, 4, 4)[samples_code],
            "colorFormat": PROFILE_TARGET_COLOR_FORMATS[color_code] if color_code < len(PROFILE_TARGET_COLOR_FORMATS) else "?",
            "depthFormat": PROFILE_TARGET_DEPTH_FORMATS[depth_code] if depth_code < len(PROFILE_TARGET_DEPTH_FORMATS) else "?",
            "hasColor": bool(flags & 1), "hasDepth": bool(flags & 2), "hasStencil": bool(flags & 4),
            "swizzled": bool(flags & 8), "colorStandIn": bool(flags & 0x10),
            "depthTiled": tiled, "depthCompressed": compressed,
            "depthSource": PROFILE_TARGET_DEPTH_SOURCES[depth_source] if depth_source < len(PROFILE_TARGET_DEPTH_SOURCES) else "?",
            "depthTile": ((packed >> 43) & 0x7) if tiled else None,
            "depthFirstTag": ((packed >> 46) & 0x1FFFF) if compressed else None,
            "multisampleFilter": "convolution" if (packed >> 63) & 1 else "tent"}


def profile_decode_draw_geometry(value, extra):
    """The DRAW_GEOMETRY record: a captured indexed draw through the FIFO vertex cache model."""
    misses, triangles = value if isinstance(value, list) else [value & 0xFFFFFFFF, (value >> 32) & 0xFFFFFFFF]
    return {"misses": misses, "triangles": triangles,
            "missRatio": misses / triangles if triangles else 0.0, "cacheSize": extra}


def profile_decode_sampling(value, extra):
    """The DRAW_SAMPLING record as four units' sampling facts (profile.hpp EventType::DRAW_SAMPLING)."""
    packed = profile_unpack64(value)
    units = []
    for unit in range(4):
        bits = (packed >> (unit * 16)) & 0xFFFF
        anisotropy_power = (bits >> 5) & 0x3
        size_class = (bits >> 13) & 0x7
        shader_mode = (bits >> 9) & 0x7
        units.append({"enabled": bool(bits & 1), "mipmaps": bool(bits & 2),
                      "minify": PROFILE_MINIFY_CLASSES[(bits >> 2) & 0x3], "magnifyLinear": bool(bits & 0x10),
                      "anisotropy": 1 << anisotropy_power, "swizzled": bool(bits & 0x80), "compressed": bool(bits & 0x100),
                      "shaderMode": PROFILE_SHADER_MODE_CLASSES[shader_mode] if shader_mode < len(PROFILE_SHADER_MODE_CLASSES) else "?",
                      "clipPlane": bool(bits & 0x1000), "sizeClass": size_class})
    return {"units": units, "runsWithoutTexture": profile_bits(extra, 4)}


# The NV2A findings whose cost is paid per pixel: combiner stages, texture reads and filtering, texture shaders.
PROFILE_NV2A_PIXEL_FINDINGS = frozenset({"F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8"})


class _ProfileFinding:
    """One finding's draws, the call sites they came from, and its captured-frame pixels and GPU time."""
    def __init__(self, code, what, advice):
        self.code, self.what, self.advice = code, what, advice
        self.indices, self.sites, self.details = set(), {}, {}
        self.events = 0
        self.measured = {}  # draw index -> (site, cost ms, pixels, target) for the draws measured draw by draw

    def add(self, draw, index, detail=None, amount=1):
        if index in self.indices:
            return
        self.indices.add(index)
        site = draw.get("site") or "(the SDK's own)"
        entry = self.sites.setdefault(site, {"site": site, "draws": 0, "pixels": 0, "gpuMilliseconds": 0.0})
        entry["draws"] += 1
        if "gpuNanoseconds" in draw:
            entry["pixels"] += draw.get("pixels", 0)
            entry["gpuMilliseconds"] += draw["gpuNanoseconds"] / 1e6
            self.measured[index] = (site, profile_draw_cost_ms(draw), draw.get("pixels", 0), draw.get("target"))
        if detail is not None:
            self.details[detail] = self.details.get(detail, 0) + amount

    def finish(self, not_counted=frozenset()):
        """The finding's row. Its call sites come costliest first. costMilliseconds is the typical GPU time of the draws
        that carry the finding, without the draws in not_counted (for a per-pixel finding, the draws whose time is their
        vertex work); gpuMilliseconds stays the time measured for every draw that carries it."""
        if not self.indices and not self.events:
            return None
        for entry in self.sites.values():
            entry["costMilliseconds"] = 0.0
        for index, (site, cost, _pixels, _target) in self.measured.items():
            if index not in not_counted:
                self.sites[site]["costMilliseconds"] += cost
        sites = sorted(self.sites.values(), key=lambda entry: (-entry["costMilliseconds"], -entry["gpuMilliseconds"], -entry["pixels"],
                                                               -entry["draws"], entry["site"]))
        row = {"id": self.code, "what": self.what, "where": sites[0]["site"] if sites else "",
               "draws": len(self.indices) if self.indices else self.events,
               "pixels": sum(entry["pixels"] for entry in sites), "gpuMilliseconds": sum(entry["gpuMilliseconds"] for entry in sites),
               "costMilliseconds": sum(entry["costMilliseconds"] for entry in sites),
               "sites": sites[:8], "advice": self.advice, "details": self.details}
        left_out = sorted({self.measured[index][0] for index in not_counted if index in self.measured})
        if left_out:
            row["vertexBoundSites"] = left_out
        return row


def profile_target_culling_reasons(target):
    """Why a render target's depth buffer cannot be culled (PERFORMANCE.md section 4), from its TARGET record."""
    reasons = []
    if not target.get("hasDepth") or target.get("depthFormat") == "none":
        reasons.append("no depth buffer")
        return reasons
    if target.get("depthFormat") == "Z16":
        reasons.append("16-bit depth")
    if target.get("depthSource") == "depth texture":
        reasons.append("depth texture")
    if target.get("swizzled"):
        reasons.append("power-of-two (swizzled) depth target")
    if not target.get("depthTiled"):
        reasons.append("not tiled")
    return reasons


def profile_parse_nv2a_answer(text):
    """OXOS-NV2A? tiles' answer: the raw line, the tile region registers and the depth compression registers."""
    if isinstance(text, bytes):
        text = text.decode(errors="replace")
    line = text.strip().splitlines()[0] if text.strip() else ""
    words = line.split()
    if not words or words[0] != "OXOS-NV2A":
        return None
    tokens = {}
    for word in words[1:]:
        key, separator, value = word.partition("=")
        if separator:
            tokens[key] = value
    tiles = {}
    for tile in range(8):
        value = tokens.get(f"tile{tile}")
        if not value:
            continue
        parts = value.split(",")
        if len(parts) >= 3:
            try:
                tiles[tile] = {"start": int(parts[0], 16), "limit": int(parts[1], 16), "pitch": int(parts[2], 16)}
            except ValueError:
                pass
    zcomp = {}
    for tile in range(8):
        value = tokens.get(f"zcomp{tile}")
        if value is not None:
            try:
                zcomp[tile] = int(value, 16)
            except ValueError:
                pass
    return {"line": line, "tokens": tokens, "tiles": tiles, "zcomp": zcomp}


def profile_nv2a_hardware_check(target_rows, hardware, only=None):
    """Compares a render target's TARGET record with the hardware's OXOS-NV2A? tiles registers. only limits it to one
    target number (the target drawing at the capture's end: a freed target's tile may be released or reused)."""
    if not hardware:
        return None
    answer = hardware if isinstance(hardware, dict) and "tiles" in hardware and "zcomp" in hardware else profile_parse_nv2a_answer(hardware.get("line") if isinstance(hardware, dict) else hardware)
    if answer is None:
        return {"available": False}
    checked, mismatches = 0, []
    for target in target_rows:
        if only is not None and target.get("target") != only:
            continue
        if not target.get("depthTiled") or target.get("depthTile") is None:
            continue
        tile_index = target["depthTile"]
        tile = answer["tiles"].get(tile_index)
        if tile is None:
            continue
        checked += 1
        start = tile["start"]
        if (start & 1) == 0 or (start & 2) == 0:
            mismatches.append({"target": target["target"], "tile": tile_index,
                               "what": "target says the depth buffer is tiled, the hardware tile is not a valid depth tile"})
            continue
        compression = answer["zcomp"].get(tile_index, 0)
        hardware_compressed = bool(compression & 0x80000000)
        hardware_first = ((compression & 0x03FFFFFC) << 2) if hardware_compressed else None
        if hardware_compressed != target.get("depthCompressed") or (hardware_compressed and hardware_first != target.get("depthFirstTag")):
            mismatches.append({"target": target["target"], "tile": tile_index, "what": "depth compression",
                               "targetValue": {"compressed": target.get("depthCompressed"), "firstTag": target.get("depthFirstTag")},
                               "hardwareValue": {"compressed": hardware_compressed, "firstTag": hardware_first}})
    return {"available": True, "targetsChecked": checked, "mismatches": mismatches, "line": answer["line"]}


def profile_nv2a_summary(draws, combiner_setups, programs, captured_unmeasured, frame_count, finding_settings=None, targets=None,
                         count_series=None, hardware=None):
    """The NV2A pipeline, target and geometry tables and findings from the PIPELINE_COMBINERS, PIPELINE_PROGRAM,
    DRAW_PIPELINE, DRAW_SAMPLING, TARGET and DRAW_GEOMETRY records (XN2, XN4). None when the capture has none."""
    clear_series = (count_series or {}).get("depth-only clears leaving stencil a frame", [])
    total_clears = sum(value for value in clear_series if value > 0)
    target_rows = []
    target_info = {}
    if targets:
        for number, target in sorted(targets.items()):
            row = dict(target)
            reasons = profile_target_culling_reasons(row)
            row["depthCulling"] = not reasons
            row["depthCullingReasons"] = reasons
            target_info[number] = row
            target_rows.append(row)
    if (not combiner_setups and not programs and not target_rows and not total_clears
            and not any(draw.get("pipeline") or draw.get("sampling") or draw.get("geometry") for draw in draws)):
        return None
    settings = dict(PROFILE_FINDING_DEFAULTS)
    if finding_settings:
        settings.update(finding_settings)
    setups = {number: dict(entry) for number, entry in combiner_setups.items()}
    setup_stats = {}
    program_stats = {}
    by_low16 = {}
    for serial, program in programs.items():
        stats = dict(program)
        stats.update({"draws": 0, "vertices": 0, "gpuMilliseconds": 0.0, "pixels": 0, "sites": {}})
        program_stats[serial] = stats
        by_low16.setdefault(serial & 0xFFFF, []).append(serial)
    draw_pipeline = {"draws": 0, "byPrimitive": {}, "indexed": 0, "nonIndexed": 0, "byVertexSource": {}, "byVertexBytes": {},
                     "depthCulling": {"on": 0, "off": 0, "stencilFail": 0, "depth16": 0, "titleOff": 0},
                     "blendOn": 0, "alphaTestOn": 0, "depthWriteOn": 0, "stencilOn": 0, "depthAlwaysWriteOn": 0,
                     "byShader": {"fixedFunction": 0, "program": 0}, "byStageCount": {}}
    sampling = {"draws": 0, "byFilter": {}, "byAnisotropy": {}, "byMinify": {},
                "units": {"enabled": 0, "anisotropic": 0, "noMipmaps": 0, "linear": 0, "compressed": 0,
                          "textureShader": 0, "clipPlane": 0, "runsWithoutTexture": 0}}
    findings = {}

    def finding(code, what, advice):
        if code not in findings:
            findings[code] = _ProfileFinding(code, what, advice)
        return findings[code]

    for index, draw in enumerate(draws):
        pipeline = draw.get("pipeline")
        sampling_state = draw.get("sampling")
        captured = "gpuNanoseconds" in draw
        pixels = draw.get("pixels", 0) if captured else 0
        gpu_ms = draw["gpuNanoseconds"] / 1e6 if captured else 0.0
        setup = None
        if pipeline:
            draw_pipeline["draws"] += 1
            primitive = pipeline["primitive"]
            draw_pipeline["byPrimitive"][primitive] = draw_pipeline["byPrimitive"].get(primitive, 0) + 1
            draw_pipeline["indexed" if pipeline["indexed"] else "nonIndexed"] += 1
            source = pipeline["vertexSource"]
            draw_pipeline["byVertexSource"][source] = draw_pipeline["byVertexSource"].get(source, 0) + 1
            vertex_bytes = str(pipeline["vertexBytes"])
            draw_pipeline["byVertexBytes"][vertex_bytes] = draw_pipeline["byVertexBytes"].get(vertex_bytes, 0) + 1
            draw_pipeline["byShader"]["program" if pipeline["program"] else "fixedFunction"] += 1
            for name, flag in (("blendOn", "blend"), ("alphaTestOn", "alphaTest"), ("depthWriteOn", "depthWrite"),
                                ("stencilOn", "stencil")):
                if pipeline[flag]:
                    draw_pipeline[name] += 1
            if pipeline.get("depthAlwaysWrite") and pipeline["depthWrite"]:
                draw_pipeline["depthAlwaysWriteOn"] += 1
            depth_culling = draw_pipeline["depthCulling"]
            if pipeline["depthCulling"]:
                depth_culling["on"] += 1
            else:
                depth_culling["off"] += 1
                if "stencil fail operation" in pipeline["depthCullingOff"]:
                    depth_culling["stencilFail"] += 1
                if "16-bit depth" in pipeline["depthCullingOff"]:
                    depth_culling["depth16"] += 1
                if "title turned it off" in pipeline["depthCullingOff"]:
                    depth_culling["titleOff"] += 1
            setup_number = pipeline["setup"]
            setup = setups.get(setup_number)
            if setup is None:
                setup = {"setup": setup_number, "unknown": True, "stages": None, "deadStages": [], "copyOnlyStages": [],
                         "readsTextureUnits": [], "enabledTextureUnits": [], "shaderReadTextureUnits": [], "constantsRead": [],
                         "finalInputs": []}
                setups[setup_number] = setup
            stats = setup_stats.setdefault(setup_number, {"draws": 0, "vertices": 0, "gpuMilliseconds": 0.0, "pixels": 0, "sites": {}})
            stats["draws"] += 1
            stats["vertices"] += draw.get("elements", 0)
            stats["gpuMilliseconds"] += gpu_ms
            stats["pixels"] += pixels
            site = draw.get("site") or "(the SDK's own)"
            stats["sites"][site] = stats["sites"].get(site, 0) + 1
            if captured:
                stages = setup["stages"] or 0
                entry = draw_pipeline["byStageCount"].setdefault(stages, {"stages": stages, "draws": 0, "pixels": 0,
                                                                           "gpuMilliseconds": 0.0})
                entry["draws"] += 1
                entry["pixels"] += pixels
                entry["gpuMilliseconds"] += gpu_ms
            if pipeline["program"]:
                serial = pipeline["programSerial"]
                candidates = by_low16.get(serial, [])
                key = candidates[0] if candidates else ("unknown", serial)
                stats = program_stats.get(key)
                if stats is None:
                    stats = {"serial": serial, "slots": None, "kind": "unknown", "attributesRead": [], "outputsWritten": [],
                             "constantsRead": None, "unknown": True, "draws": 0, "vertices": 0, "gpuMilliseconds": 0.0,
                             "pixels": 0, "sites": {}, "_indices": []}
                    program_stats[key] = stats
                if "_indices" not in stats:
                    stats["_indices"] = []
                if "_vertices" not in stats:
                    stats["_vertices"] = []
                stats["draws"] += 1
                stats["vertices"] += draw.get("elements", 0)
                stats["gpuMilliseconds"] += gpu_ms
                stats["pixels"] += pixels
                stats["sites"][site] = stats["sites"].get(site, 0) + 1
                stats["_indices"].append(index)
                stats["_vertices"].append(draw.get("elements", 0))
                if stats["slots"] is not None and stats["slots"] * draw.get("elements", 0) >= settings["heavyProgramLoad"]:
                    finding("F9", "heavy vertex load", "PERFORMANCE.md section 4: shorten vertex programs or reduce vertices; "
                            "rank programs by slots times vertices.").add(draw, index)
            else:
                lights = pipeline["lights"]
                if lights > 0:
                    if lights * draw.get("elements", 0) >= settings["heavyLightingLoad"]:
                        finding("F9", "heavy vertex load", "PERFORMANCE.md section 4: reduce enabled lights or vertices "
                                "(fixed-function lighting is per vertex).").add(draw, index, f"{lights} lights")
            # Combiner findings F1-F3.
            if setup.get("deadStages") or setup.get("copyOnlyStages"):
                if (not captured) or pixels > 0:
                    what = "dead or copy-only combiner stage"
                    f1 = finding("F1", what, "PERFORMANCE.md section 4: merge passes into the combiners; remove stages whose "
                                 "outputs nothing reads.")
                    f1.add(draw, index)
                    if setup.get("deadStages"):
                        f1.details["dead stages"] = f1.details.get("dead stages", 0) + len(setup["deadStages"])
                    if setup.get("copyOnlyStages"):
                        f1.details["copy-only stages"] = f1.details.get("copy-only stages", 0) + len(setup["copyOnlyStages"])
            unread = sorted(set(setup["enabledTextureUnits"]) - set(setup["readsTextureUnits"]) - set(setup["shaderReadTextureUnits"]))
            if unread:
                finding("F2", "texture bound but never read", "PERFORMANCE.md section 4: disable unused texture units or read "
                        "their stage; every enabled stage costs texture setup and reads.").add(draw, index, f"unit {unread[0]}" if len(unread) == 1 else "units")
            stages = setup["stages"] or 0
            if stages >= settings["longStageCount"] and captured and pixels >= settings["longStageMinPixels"]:
                finding("F3", "long combiner set-up over many pixels", "PERFORMANCE.md section 4: fewer general stages cost less fill; "
                        "merge passes into fewer combiners.").add(draw, index, f"{stages} stages")
            # Depth culling off (F10).
            if not pipeline["depthCulling"]:
                reasons = ", ".join(pipeline["depthCullingOff"]) if pipeline["depthCullingOff"] else "off"
                finding("F10", "depth culling off", "PERFORMANCE.md section 4: keep Z-cull on; prefer Z24S8, avoid stencil "
                        "fail operations and do not disable culling.").add(draw, index, reasons)
            elements = draw.get("elements", 0)
            # GL_ALWAYS with depth writes (F13).
            if pipeline.get("depthAlwaysWrite") and pipeline["depthWrite"] and captured and pixels >= settings["alwaysDepthMinPixels"]:
                finding("F13", "GL_ALWAYS with depth writes", "PERFORMANCE.md section 4: avoid GL_ALWAYS with depth writes on "
                        "big surfaces; the packets cannot be stored compressed.").add(draw, index)
            # Geometry (F14-F16).
            if primitive == "triangles" and not pipeline["indexed"] and elements >= settings["largeMeshVertices"]:
                finding("F14", "unindexed triangle lists on large meshes", "PERFORMANCE.md section 7: index the mesh "
                        "(glDrawElements or glDrawRangeElements with 16-bit indices) so shared vertices are transformed once.").add(draw, index)
            if pipeline["vertexBytes"] > settings["fatVertexBytes"] and elements >= settings["largeMeshVertices"]:
                finding("F15", "fat vertices on large meshes", "PERFORMANCE.md section 7: compact vertex formats (4-byte "
                        "colours, 16-bit components, fewer attributes) to cut vertex fetch and staging bandwidth.").add(
                            draw, index, "vertex bytes", pipeline["vertexBytes"])
            geometry = draw.get("geometry")
            if (geometry and geometry["triangles"] > 0 and elements >= settings["largeMeshVertices"]
                    and geometry["missRatio"] > settings["vertexCacheMissRatio"]):
                finding("F16", "poor index order for the vertex cache", "PERFORMANCE.md section 7: order indices so each "
                        "triangle reuses recently used vertices (a vertex-cache-aware reorder); measure with the FIFO cache "
                        "model.").add(draw, index)
            target = target_info.get(draw.get("target"))
            if target is not None and not target["depthCulling"]:
                reason = target["depthCullingReasons"][0] if target["depthCullingReasons"] else "not cullable"
                finding("F17", "render target whose depth buffer cannot be culled", "PERFORMANCE.md section 4: use a tiled "
                        "Z24S8 depth buffer: the window's, a depth renderbuffer up to the fifth, not power-of-two, not 16-bit, "
                        "not a depth texture.").add(draw, index, reason)
        if sampling_state:
            sampling["draws"] += 1
            pairs, anisotropies, minifies = set(), set(), set()
            shader_chain = []
            for unit_index, unit in enumerate(sampling_state["units"]):
                if unit["enabled"]:
                    sampling["units"]["enabled"] += 1
                    pairs.add((unit["minify"], unit["anisotropy"]))
                    anisotropies.add(unit["anisotropy"])
                    minifies.add(unit["minify"])
                    if unit["anisotropy"] > 1:
                        sampling["units"]["anisotropic"] += 1
                    if not unit["mipmaps"]:
                        sampling["units"]["noMipmaps"] += 1
                    if not unit["swizzled"]:
                        sampling["units"]["linear"] += 1
                    if unit["compressed"]:
                        sampling["units"]["compressed"] += 1
                    if unit["shaderMode"] != "none":
                        sampling["units"]["textureShader"] += 1
                    if unit["clipPlane"]:
                        sampling["units"]["clipPlane"] += 1
                if unit_index in sampling_state["runsWithoutTexture"]:
                    sampling["units"]["runsWithoutTexture"] += 1
                if unit["shaderMode"] in ("dependent read", "dot product"):
                    shader_chain.append(unit_index)
            for minify, anisotropy in pairs:
                key = f"{minify}, {anisotropy}x"
                entry = sampling["byFilter"].setdefault(key, {"minify": minify, "anisotropy": anisotropy, "draws": 0, "pixels": 0,
                                                               "gpuMilliseconds": 0.0})
                entry["draws"] += 1
                entry["pixels"] += pixels
                entry["gpuMilliseconds"] += gpu_ms
            for anisotropy in anisotropies:
                key = f"{anisotropy}x"
                entry = sampling["byAnisotropy"].setdefault(key, {"anisotropy": anisotropy, "draws": 0, "pixels": 0,
                                                                   "gpuMilliseconds": 0.0})
                entry["draws"] += 1
                entry["pixels"] += pixels
                entry["gpuMilliseconds"] += gpu_ms
            for minify in minifies:
                entry = sampling["byMinify"].setdefault(minify, {"minify": minify, "draws": 0, "pixels": 0, "gpuMilliseconds": 0.0})
                entry["draws"] += 1
                entry["pixels"] += pixels
                entry["gpuMilliseconds"] += gpu_ms
            enabled_units = [unit for unit in sampling_state["units"] if unit["enabled"]]
            if any(unit["anisotropy"] > 1 for unit in enabled_units):
                finding("F4", "anisotropic filtering on", "PERFORMANCE.md section 7: leave anisotropic filtering off unless the "
                        "surface needs it.").add(draw, index)
            large_no_mipmaps = [unit for unit in enabled_units if not unit["mipmaps"]
                                and unit["sizeClass"] >= settings["largeTextureSizeClass"]]
            if large_no_mipmaps:
                finding("F5", "large texture without mipmaps", "PERFORMANCE.md section 7: mipmap anything minified; use "
                        "power-of-two swizzled textures.").add(draw, index)
            linear = [unit for unit in enabled_units if not unit["swizzled"] and not unit["compressed"]
                      and unit["sizeClass"] >= settings["linearTextureSizeClass"]]
            if linear:
                finding("F6", "linear (non-power-of-two) texture", "PERFORMANCE.md section 7: power-of-two swizzled textures "
                        "sample fastest.").add(draw, index)
            if pipeline and pipeline["textureShader"] and setup is not None and setup.get("stages") is not None:
                reads = set(setup["readsTextureUnits"]) | set(setup["shaderReadTextureUnits"])
                unread = [unit_index for unit_index, unit in enumerate(sampling_state["units"])
                          if unit["shaderMode"] != "none" and unit_index not in reads]
                if unread:
                    chain = 0
                    run = 0
                    for unit in sampling_state["units"]:
                        if unit["shaderMode"] in ("dependent read", "dot product"):
                            run += 1
                            chain = max(chain, run)
                        else:
                            run = 0
                    f7 = finding("F7", "texture shader stage with no effect", "PERFORMANCE.md section 4: disable texture "
                                 "shader stages whose result nothing reads.")
                    f7.add(draw, index)
                    if chain > 1:
                        f7.details["longest dependent-read chain"] = max(f7.details.get("longest dependent-read chain", 0), chain)
            clip_stages = [unit_index for unit_index, unit in enumerate(sampling_state["units"]) if unit["clipPlane"]]
            if clip_stages:
                finding("F8", "clip planes taking texture stages", "PERFORMANCE.md section 4: clip planes occupy texture "
                        "stages and their coordinate generation.").add(draw, index, f"{len(clip_stages)} stage(s)")
    # Heavy vertex load found over a program's filled-in record after its draws were seen (thresholds are per draw above;
    # also flag programs whose average per frame is high when their slots arrived after the first draws).
    for stats in program_stats.values():
        if stats.get("slots") is not None and stats["vertices"] / max(frame_count, 1) * stats["slots"] >= settings["heavyProgramLoad"]:
            for index in stats.get("_indices", []):
                if index < len(draws):
                    finding("F9", "heavy vertex load", "PERFORMANCE.md section 4: shorten vertex programs or reduce vertices; "
                            "rank programs by slots times vertices.").add(draws[index], index)
    # F12 from the per-frame depth-only clear count events.
    if total_clears > 0:
        f12 = _ProfileFinding("F12", "depth-only clear after stencil was written",
                              "PERFORMANCE.md section 4: clear depth and stencil together (or while no draw has written "
                              "stencil); a depth-only clear leaves the buffer uncompressed.")
        frames_with_clears = sum(1 for value in clear_series if value > 0)
        f12.events = total_clears
        f12.sites["glClear (depth only)"] = {"site": "glClear (depth only)", "draws": total_clears, "pixels": 0, "gpuMilliseconds": 0.0}
        f12.details = {"clears": total_clears, "frames with clears": frames_with_clears}
        findings["F12"] = f12
    # F11 from the captured frame's unmeasured counts.
    if captured_unmeasured and sum(captured_unmeasured.values()) > 0:
        total = sum(captured_unmeasured.values())
        findings["F11"] = _ProfileFinding("F11", "unmeasured draws in the captured frame",
                                          "docs/profiler.md, GPU frame: shorten the captured frame, raise --frame-draws, or end the "
                                          "title's pixel query before the captured frame.")
        findings["F11"].indices = set(range(-1, -1 - total, -1))
        findings["F11"].sites["frame capture"] = {"site": "frame capture", "draws": total, "pixels": 0, "gpuMilliseconds": 0.0}
        findings["F11"].details = {cause: count for cause, count in captured_unmeasured.items() if count}
    setup_rows = []
    for number, setup in sorted(setups.items()):
        row = dict(setup)
        stats = setup_stats.get(number, {"draws": 0, "vertices": 0, "gpuMilliseconds": 0.0, "pixels": 0, "sites": {}})
        row.update({"draws": stats["draws"], "vertices": stats["vertices"], "gpuMilliseconds": stats["gpuMilliseconds"],
                    "pixels": stats["pixels"],
                    "where": max(stats["sites"], key=stats["sites"].get) if stats["sites"] else ""})
        setup_rows.append(row)
    setup_rows.sort(key=lambda row: (-row["draws"], -row["gpuMilliseconds"], row["setup"]))
    program_rows = []
    for key, stats in program_stats.items():
        row = {name: value for name, value in stats.items() if not name.startswith("_")}
        vertices = stats["vertices"]
        slots = stats.get("slots")
        row["vertexLoad"] = slots * vertices if slots is not None else None
        row["vertexLoadPerFrame"] = (row["vertexLoad"] / max(frame_count, 1)) if row["vertexLoad"] is not None else None
        row["where"] = max(stats["sites"], key=stats["sites"].get) if stats["sites"] else ""
        program_rows.append(row)
    program_rows.sort(key=lambda row: (-(row["vertexLoad"] or 0), -row["draws"]))
    draw_pipeline["byStageCount"] = [draw_pipeline["byStageCount"][key] for key in sorted(draw_pipeline["byStageCount"])]
    sampling["byFilter"] = sorted(sampling["byFilter"].values(), key=lambda entry: -entry["draws"])
    sampling["byAnisotropy"] = sorted(sampling["byAnisotropy"].values(), key=lambda entry: entry["anisotropy"])
    sampling["byMinify"] = sorted(sampling["byMinify"].values(), key=lambda entry: entry["minify"])
    # A measured draw with a heavy vertex load that covers a small part of its target spends its GPU time on vertices:
    # the per-pixel findings (combiner stages, texture reads, filtering) list its call site but do not count its time.
    vertex_bound = set()
    if "F9" in findings:
        share = PROFILE_FINDING_RULES["costly_draw_few_pixels"]["thresholds"]["maxPixelsShare"]
        for index, (_site, _cost, pixels, target) in findings["F9"].measured.items():
            info = target_info.get(target) or {}
            target_pixels = (info.get("width") or 0) * (info.get("height") or 0)
            if target_pixels and pixels <= target_pixels * share:
                vertex_bound.add(index)
    finding_list = []
    for code in sorted(findings, key=lambda value: int(value[1:])):
        finished = findings[code].finish(vertex_bound if code in PROFILE_NV2A_PIXEL_FINDINGS else frozenset())
        if finished is not None:
            finding_list.append(finished)
    result = {"combinerSetups": setup_rows, "programs": program_rows, "drawPipeline": draw_pipeline, "sampling": sampling,
              "targets": target_rows, "findings": finding_list}
    if hardware:
        last_target = next((draw.get("target") for draw in reversed(draws) if draw.get("target") is not None), None)
        check = profile_nv2a_hardware_check(target_rows, hardware, only=last_target)
        if check is not None:
            result["hardwareCheck"] = check
    return result


def profile_gpu_sampling_summary(capture, draws, nv2a_summary, frame_positions, cycles):
    """GPU time over the whole capture from the sampler's GPU get/put fields: each kept sample
    weights the interval (1 / hz) and is attributed to the draw whose push buffer block holds its GpuGet, by call site,
    combiner set-up, vertex program and pass (draw span). Positions are unwrapped with the push buffer ring's size and
    the sample times pick the lap. None without GPU fields or the push buffer's region."""
    cpu = capture.get("cpuSamples") or {}
    samples = cpu.get("samples") or []
    gpu_values = cpu.get("gpu")
    region = capture.get("pushBuffer") or {}
    size, base = int(region.get("size") or 0), int(region.get("base") or 0)
    if not samples or not gpu_values or len(gpu_values) != len(samples) or not any(value is not None for value in gpu_values) or not size:
        return None
    first_time = capture["events"][0][1] if capture.get("events") else 0
    marks = []
    for draw in draws:
        position = draw.get("pushBufferPosition")
        if position is not None:
            marks.append({"time": draw["at"], "offset": int(position), "draw": draw})
    for entry in frame_positions or []:
        marks.append({"time": (entry["time"] - first_time) / cycles, "offset": int(entry["position"]), "frame": entry["frame"]})
    if not marks:
        return None
    marks.sort(key=lambda mark: (mark["time"], 0 if "draw" in mark else 1))
    last_offset, unwrapped = None, 0
    for mark in marks:
        offset = mark["offset"] % size
        if last_offset is None:
            unwrapped = offset
        else:
            unwrapped += (offset - last_offset) % size
        mark["unwrapped"] = unwrapped
        last_offset = offset
    ranges = []
    for index, mark in enumerate(marks):
        draw = mark.get("draw")
        if draw is None:
            continue
        start = mark["unwrapped"]
        end = marks[index + 1]["unwrapped"] if index + 1 < len(marks) else start
        if end > start:
            ranges.append((start, end, draw))
    ranges.sort(key=lambda item: item[0])
    range_starts = [item[0] for item in ranges]
    mark_times = [mark["time"] for mark in marks]
    setups = {entry["setup"]: entry for entry in (nv2a_summary or {}).get("combinerSetups", [])}
    programs = {}
    for entry in (nv2a_summary or {}).get("programs", []):
        if entry.get("serial") is not None:
            programs.setdefault(int(entry["serial"]) & 0xFFFF, entry)
    site_stats, setup_stats, program_stats, pass_stats = {}, {}, {}, {}

    def add(table, key, draw, fields):
        entry = table.get(key)
        if entry is None:
            entry = dict(fields)
            entry.update({"draws": set(), "samples": 0, "gpuMilliseconds": 0.0})
            table[key] = entry
        entry["draws"].add(id(draw))
        entry["samples"] += 1
        entry["gpuMilliseconds"] += interval

    interval = 1000.0 / (cpu.get("hz") or 1000)
    gpu_samples = busy_samples = draw_samples = idle_samples = other_samples = 0
    last_offset = last_unwrapped = None
    for sample, value in zip(samples, gpu_values):
        if value is None:
            continue
        time_ms = (sample[0] - first_time) / cycles
        gpu_get, gpu_put, busy = value
        offset = ((int(gpu_get) & 0x03FFFFFF) - base) % size
        if last_offset is None:
            position = bisect.bisect_right(mark_times, time_ms) - 1
            expected = marks[position]["unwrapped"] if position >= 0 else marks[0]["unwrapped"]
            sample_unwrapped = offset + math.floor((expected - offset) / size + 0.5) * size
        else:
            sample_unwrapped = last_unwrapped + (offset - last_offset) % size
        last_offset, last_unwrapped = offset, sample_unwrapped
        gpu_samples += 1
        if busy:
            busy_samples += 1
        draw = None
        range_index = bisect.bisect_right(range_starts, sample_unwrapped) - 1
        if range_index >= 0:
            start, end, candidate = ranges[range_index]
            if start <= sample_unwrapped < end:
                draw = candidate
        if draw is None:
            if busy:
                other_samples += 1
            else:
                idle_samples += 1
            continue
        draw_samples += 1
        draw["sampledGpuMilliseconds"] = draw.get("sampledGpuMilliseconds", 0.0) + interval
        draw["sampledGpuSamples"] = draw.get("sampledGpuSamples", 0) + 1
        site = draw.get("site") or "(the SDK's own)"
        add(site_stats, site, draw, {"site": site})
        setup_number = draw.get("setupNumber")
        if setup_number is not None:
            setup_row = setups.get(setup_number)
            add(setup_stats, setup_number, draw, {"setup": setup_number, "stages": setup_row.get("stages") if setup_row else None})
        pipeline = draw.get("pipeline")
        if pipeline and pipeline.get("program"):
            serial = pipeline.get("programSerial")
            program_row = programs.get(int(serial) & 0xFFFF) if serial is not None else None
            key = serial if serial is not None else -1
            add(program_stats, key, draw, {"serial": program_row.get("serial") if program_row else serial,
                                           "slots": program_row.get("slots") if program_row else None,
                                           "kind": program_row.get("kind") if program_row else "unknown"})
        span = draw.get("span") or "(no pass)"
        add(pass_stats, span, draw, {"span": span})
    total_ms = draw_samples * interval

    def rows(table, key_name):
        result = []
        for entry in table.values():
            row = {key: value for key, value in entry.items() if key != "draws"}
            row["draws"] = len(entry["draws"])
            row["share"] = entry["gpuMilliseconds"] / total_ms if total_ms > 0 else 0.0
            result.append(row)
        result.sort(key=lambda row: (-row["gpuMilliseconds"], row.get(key_name) if row.get(key_name) is not None else 0))
        return result

    return {"hz": cpu.get("hz") or 0, "mode": cpu.get("mode", "title"), "resolutionMilliseconds": interval,
            "samples": len(samples), "gpuSamples": gpu_samples, "busySamples": busy_samples, "drawSamples": draw_samples,
            "idleSamples": idle_samples, "otherSamples": other_samples,
            "estimatedDrawGpuMilliseconds": total_ms, "idleMilliseconds": idle_samples * interval,
            "otherMilliseconds": other_samples * interval,
            "byCallSite": rows(site_stats, "site"), "byCombinerSetup": rows(setup_stats, "setup"),
            "byProgram": rows(program_stats, "serial"), "byPass": rows(pass_stats, "span")}


def profile_draw_summary(draws, cycles, frames):
    """The draws' summary (with --draws): a frame's draws and their cost by part, the state groups sent (the share of
    draws that sent each), and the draws by the span they were made in. Times in microseconds a draw."""
    if not draws:
        return {"count": 0}
    count = len(draws)
    microseconds = lambda total: total / count / cycles * 1000.0  # noqa: E731
    parts = [sum(draw["parts"][index] for draw in draws) for index in range(9)]
    # The console times the program, texture stages and combiners inside the state it sends: the rest is "other state".
    parts[0] = max(0, parts[0] - parts[1] - parts[2] - parts[3])
    # What no part covers: the call's argument checks, index writing and the passes' own words.
    rest = max(0, sum(draw["cycles"] for draw in draws) - sum(parts))
    groups = {name: sum(1 for draw in draws if draw["groups"] & (1 << bit)) / count for bit, name in enumerate(PROFILE_DRAW_GROUPS)}
    spans, sites = {}, {}
    for draw in draws:
        entry = spans.setdefault(draw["span"] or "(no span)", {"draws": 0, "cycles": 0})
        entry["draws"] += 1
        entry["cycles"] += draw["cycles"]
        site = sites.setdefault(draw.get("site", ""), {"draws": 0, "cycles": 0, "state": 0, "groups": [0] * len(PROFILE_DRAW_GROUPS),
                                                       "span": draw["span"] or "(no span)"})
        site["draws"] += 1
        site["cycles"] += draw["cycles"]
        site["state"] += draw["parts"][0]
        for bit in range(len(PROFILE_DRAW_GROUPS)):
            if draw["groups"] & (1 << bit):
                site["groups"][bit] += 1
    return {
        "count": count, "perFrame": count / frames, "averageMicroseconds": microseconds(sum(draw["cycles"] for draw in draws)),
        "elementsPerDraw": sum(draw["elements"] for draw in draws) / count,
        "parts": {"other state": microseconds(parts[0]), "vertex program": microseconds(parts[1]), "texture stages": microseconds(parts[2]),
                  "combiners": microseconds(parts[3]), "client-array staging": microseconds(parts[4]), "draw checks": microseconds(parts[5]),
                  "GPU claim and texture bindings": microseconds(parts[6]), "vertex setup": microseconds(parts[7]),
                  "push buffer block": microseconds(parts[8]), "rest of the draw call": microseconds(rest)},
        "stagedKilobytesPerFrame": sum(draw["stagedBytes"] for draw in draws) / frames / 1024.0,
        "groupsSent": dict(sorted(((name, share) for name, share in groups.items() if share > 0), key=lambda item: -item[1])),
        "bySpan": {name: {"draws": entry["draws"] / frames, "averageMicroseconds": entry["cycles"] / entry["draws"] / cycles * 1000.0}
                   for name, entry in sorted(spans.items(), key=lambda item: -item[1]["cycles"])},
        # Where the draws were made: the line that called the GL, with its draws a frame, their CPU time a frame and each,
        # and the state they sent (the share of its draws that sent each group).
        "bySite": [{"site": site, "span": entry["span"], "draws": entry["draws"] / frames,
                    "microsecondsPerFrame": entry["cycles"] / frames / cycles * 1000.0,
                    "averageMicroseconds": entry["cycles"] / entry["draws"] / cycles * 1000.0,
                    "stateMicroseconds": entry["state"] / entry["draws"] / cycles * 1000.0,
                    "sent": {name: entry["groups"][bit] / entry["draws"] for bit, name in enumerate(PROFILE_DRAW_GROUPS) if entry["groups"][bit]}}
                   for site, entry in sorted(sites.items(), key=lambda item: -item[1]["cycles"])][:30],
    }


def profile_compare_rows(first, second):
    """Two reports' measures side by side, in the order and with the names of VS Code's comparison (profile_model.ts
    compareModels): rows of {section, name, a, b, unit}, None where a capture has no such measure."""
    rows = []

    def add(section, name, a, b, unit, direction="down"):
        rows.append({"section": section, "name": name, "a": a, "b": b, "unit": unit, "direction": direction})

    def both(left, right, section, unit):
        values = {}
        for name, value in left:
            values[name] = [value, None]
        for name, value in right:
            values[name] = [values.get(name, [None])[0], value]
        for name, (a, b) in sorted(values.items(), key=lambda item: -max(item[1][0] or 0, item[1][1] or 0)):
            add(section, name, a, b, unit)

    def frames(report):
        return max(report["frames"]["count"], 1)

    add("frames", "average", first["frames"]["averageMilliseconds"], second["frames"]["averageMilliseconds"], "ms")
    add("frames", "longest", first["frames"]["longestMilliseconds"], second["frames"]["longestMilliseconds"], "ms")
    add("frames", "GPU average", first["gpu"]["averageMilliseconds"] if first["gpu"]["frames"] else None,
        second["gpu"]["averageMilliseconds"] if second["gpu"]["frames"] else None, "ms")
    both([(name, entry["averageMilliseconds"]) for name, entry in first["gpu"]["passes"].items()],
         [(name, entry["averageMilliseconds"]) for name, entry in second["gpu"]["passes"].items()], "GPU passes", "ms")
    both([(name, entry["selfMilliseconds"] / frames(first)) for name, entry in first["spans"].items()],
         [(name, entry["selfMilliseconds"] / frames(second)) for name, entry in second["spans"].items()], "spans (self, ms/frame)", "ms")
    both([(name, entry["milliseconds"] / frames(first)) for name, entry in first["waits"].items()],
         [(name, entry["milliseconds"] / frames(second)) for name, entry in second["waits"].items()], "GPU waits (ms/frame)", "ms")
    if first["draws"]["count"] or second["draws"]["count"]:
        draws = [report["draws"] if report["draws"]["count"] else None for report in (first, second)]
        add("draws", "per frame", *[entry["perFrame"] if entry else None for entry in draws], "")
        add("draws", "CPU per draw", *[entry["averageMicroseconds"] if entry else None for entry in draws], "µs")
    both([(entry["function"], entry["share"] * 100) for entry in first["cpu"].get("self", [])[:10]],
         [(entry["function"], entry["share"] * 100) for entry in second["cpu"].get("self", [])[:10]], "CPU self time", "%")
    both([(entry["function"], entry["samples"] / frames(first)) for entry in first["cpu"].get("self", [])[:10]],
         [(entry["function"], entry["samples"] / frames(second)) for entry in second["cpu"].get("self", [])[:10]],
         "CPU self samples (per frame)", "")
    first_counters = first["cpu"].get("counters") or {}
    second_counters = second["cpu"].get("counters") or {}
    if first_counters or second_counters:
        def frame_counter_values(report, counters):
            result = []
            average = (counters.get("frames") or {}).get("average")
            events_ = counters.get("events") or []
            if average:
                result = [(events_[i], average[i]) for i in range(min(2, len(average), len(events_)))]
            return result
        both(frame_counter_values(first, first_counters), frame_counter_values(second, second_counters),
             "hardware counters (per frame)", "")
        def span_counter_values(report, counters):
            result = []
            events_ = counters.get("events") or []
            frames_ = max(report["frames"]["count"], 1)
            for span_name, entry in (counters.get("spans") or {}).items():
                for index, event in enumerate(events_[:2]):
                    result.append((f"{span_name} {event}", entry["total"][index] / frames_))
            return result
        both(span_counter_values(first, first_counters), span_counter_values(second, second_counters),
             "hardware counters by span (per frame)", "")
    for label, key in (("min free memory", "freeMemoryLowest"), ("peak heap", "heapUsedHighest"), ("peak GPU heap", "gpuHeapUsedHighest")):
        a, b = first["memory"][key], second["memory"][key]
        if a is not None or b is not None:
            add("memory", label, None if a is None else a / 1024, None if b is None else b / 1024, "KB",
                "up" if key == "freeMemoryLowest" else "down")
    if first["allocations"]["made"] or second["allocations"]["made"]:
        add("allocations", "outstanding at end", first["allocations"].get("outstandingBytes", 0) / 1024,
            second["allocations"].get("outstandingBytes", 0) / 1024, "KB")
        add("allocations", "per frame", first["allocations"].get("perFrame", 0), second["allocations"].get("perFrame", 0), "")
    if first["files"]["calls"] or second["files"]["calls"]:
        add("files", "calls", first["files"]["calls"], second["files"]["calls"], "")
        add("files", "total time", first["files"].get("milliseconds", 0), second["files"].get("milliseconds", 0), "ms")
        add("files", "bytes read", first["files"].get("readBytes", 0) / 1024, second["files"].get("readBytes", 0) / 1024, "KB")
    both([(kind, entry["bytes"] / 1024) for kind, entry in first["resources"].get("byKind", {}).items()],
         [(kind, entry["bytes"] / 1024) for kind, entry in second["resources"].get("byKind", {}).items()], "resources", "KB")
    both([(entry["site"], entry["bytes"] / 1024) for entry in first["allocations"].get("bySite", [])],
         [(entry["site"], entry["bytes"] / 1024) for entry in second["allocations"].get("bySite", [])],
         "outstanding allocations by site", "KB")
    return rows


def read_profile_capture(path):
    """A .xprof file's capture, or a failure saying why not."""
    try:
        capture = json.loads(pathlib.Path(path).read_text())
    except (OSError, ValueError) as error:
        fail(f"{path}: {error}")
    if capture.get("format") != "xodk-profile":
        fail(f"{path} is not an XODK profile capture")
    return capture


def profile_row_change(row, noise=0.05):
    """A compare row's direction against the noise band: improved, regressed, within noise, same or missing."""
    a, b = row.get("a"), row.get("b")
    if a is None or b is None:
        return "missing"
    delta = b - a
    if delta == 0:
        return "same"
    up_better = row.get("direction") == "up"
    better = (delta > 0) == up_better
    if a == 0:
        return "improved" if better else "regressed"
    if abs(delta) / abs(a) <= noise:
        return "within noise"
    return "improved" if better else "regressed"


def profile_compare_verdict(rows, noise=0.05):
    """One-line opinion on two captures: what improved most, what regressed, and whether frame time moved."""
    changed = []
    for row in rows:
        status = profile_row_change(row, noise)
        row["status"] = status
        if status in ("improved", "regressed") and row.get("a") not in (None, 0):
            changed.append((abs((row["b"] - row["a"]) / row["a"]) * 100.0, row))
    improved = max((item for item in changed if item[1]["status"] == "improved"), default=None, key=lambda item: item[0])
    regressed = max((item for item in changed if item[1]["status"] == "regressed"), default=None, key=lambda item: item[0])

    def describe(item):
        if item is None:
            return "none"
        percent, row = item
        return (f"{row['name']} ({row['section']}: {row['a']:.2f} -> {row['b']:.2f} {row['unit']}, "
                f"{percent:.0f}% {'lower' if row['b'] < row['a'] else 'higher'})")

    frame_row = next((row for row in rows if row["section"] == "frames" and row["name"] == "average"), None)
    frame_text = "frame time not measured"
    if frame_row and frame_row.get("a") is not None and frame_row.get("b") is not None:
        change = frame_row["b"] - frame_row["a"]
        percent = (change / frame_row["a"] * 100.0) if frame_row["a"] else 0.0
        frame_text = f"frame average {frame_row['a']:.2f} -> {frame_row['b']:.2f} ms ({change:+.2f} ms, {percent:+.0f}%)"
    improved_count = sum(1 for row in rows if row.get("status") == "improved")
    regressed_count = sum(1 for row in rows if row.get("status") == "regressed")
    summary = (f"Verdict: improved {describe(improved)}; regressed {describe(regressed)}; {frame_text} "
               f"({improved_count} improved, {regressed_count} regressed beyond {noise * 100:g}% noise)")
    return {"summary": summary, "frame": frame_row, "improved": improved[1] if improved else None,
            "regressed": regressed[1] if regressed else None, "noisePercent": noise * 100.0,
            "improvedCount": improved_count, "regressedCount": regressed_count}


def profile_parse_expect(spec):
    """One --expect rule: KIND[:NAME]OPNUMBER[unit], for example span:waves<2ms or frame:average<17ms."""
    match = re.match(r"^([a-z-]+)(?::([^<>=!]+))?(<=|>=|<|>|==)(-?\d+(?:\.\d+)?)(ms|%|kb|mb|x)?$", spec.strip(), re.I)
    if not match:
        fail(f"--expect {spec!r}: give KIND[:NAME]OPVALUE, for example span:waves<2ms or frame:average<17ms")
    kind, name, op, raw, unit = match.groups()
    kind = kind.lower()
    if kind == "frame":
        kind = "frames"
    return {"spec": spec, "kind": kind, "name": (name or "").strip(), "op": op, "value": float(raw), "unit": (unit or "").lower()}


def profile_expect_values(report, rule):
    """The report values a parsed --expect rule compares, as (metric name, value, unit)."""
    kind, name = rule["kind"], rule["name"]
    if kind == "span":
        entry = (report.get("spans") or {}).get(name)
        if entry is None:
            return f"span {name} (missing)", None, "ms"
        value = entry.get("msPerFrame", entry.get("milliseconds", 0.0) / max(report["frames"].get("count", 1), 1))
        return f"span {name} inclusive", value, "ms"
    if kind == "counter":
        entry = (report.get("counters") or {}).get(name)
        return (f"counter {name}", None if entry is None else entry.get("last"), "count")
    if kind in ("pass", "gpu-pass", "gpupass"):
        entry = ((report.get("gpu") or {}).get("passes") or {}).get(name)
        return (f"pass {name} average", None if entry is None else entry.get("averageMilliseconds"), "ms")
    if kind == "frames":
        fields = {"average": "averageMilliseconds", "longest": "longestMilliseconds", "p50": "p50Milliseconds",
                  "p90": "p90Milliseconds", "p95": "p95Milliseconds", "p99": "p99Milliseconds", "budget": "budgetMs",
                  "over-budget": "overBudget", "count": "count"}
        field = fields.get(name or "average")
        if field is None:
            fail(f"--expect {rule['spec']}: frames names average, longest, p50, p90, p95, p99, budget, over-budget or count")
        value = (report.get("frames") or {}).get(field)
        unit = "count" if name in ("over-budget", "count") else "ms"
        return f"frames {name or 'average'}", value, unit
    if kind == "gpu":
        return "GPU average", (report.get("gpu") or {}).get("averageMilliseconds"), "ms"
    if kind == "overdraw":
        return "captured frame overdraw", (report.get("capturedFrame") or {}).get("overdraw"), "x"
    if kind == "allocations":
        entry = report.get("allocations") or {}
        if name in ("outstanding", "outstanding-bytes", "outstandingbytes"):
            value = entry.get("outstandingBytes")
            unit = rule.get("unit", "kb") or "kb"
            if value is not None:
                if unit == "b":
                    value = float(value)
                elif unit == "mb":
                    value /= 1024.0 * 1024.0
                else:
                    value /= 1024.0
                    unit = "kb"
            return "allocations outstanding", value, unit
        fail(f"--expect {rule['spec']}: allocations names outstanding")
    fail(f"--expect {rule['spec']}: kind {kind!r} is not span, frames, counter, pass, gpu, overdraw or allocations")
    return "", None, ""


def profile_expect_holds(actual, op, expected):
    if actual is None:
        return False
    return {"<": actual < expected, "<=": actual <= expected, ">": actual > expected, ">=": actual >= expected,
            "==": actual == expected}[op]


# A frame or GPU time that moved by less than this many milliseconds is not a regression, whatever its share.
PROFILE_REGRESSION_FLOOR_MS = 0.5


def profile_key_regression(row):
    """Whether a regressed compare row fails --fail-on-regression and check --baseline: the frame average, the longest
    frame, the GPU average, a GPU pass more than 1 ms slower, and the lowest free memory. A row that is in one capture
    only (a pass the fix added, removed or renamed) is not judged, and neither is a time that moved by less than
    PROFILE_REGRESSION_FLOOR_MS."""
    a, b = row.get("a"), row.get("b")
    if a in (None, 0) or b is None:
        return False
    if row["section"] == "frames" and row["name"] in ("average", "longest", "GPU average"):
        return b - a >= PROFILE_REGRESSION_FLOOR_MS
    if row["section"] == "GPU passes":
        return b - a > 1.0
    return row["section"] == "memory" and row["name"] == "min free memory"


def profile_compare(arguments):
    """Prints two captures' measures side by side with a verdict, optional --expect checks and --fail-on-regression;
    text or --json rows. Multiple captures on a side are averaged."""
    before_paths = getattr(arguments, "before_captures", None)
    after_paths = getattr(arguments, "after_captures", None)
    if before_paths is None or after_paths is None:
        if hasattr(arguments, "captures"):
            captures = list(arguments.captures)
            if len(captures) < 2:
                fail("compare needs at least one capture before a fix and one after: BEFORE AFTER")
            before_paths, after_paths = [captures[0]], captures[1:]
        else:
            before_paths, after_paths = [arguments.first], [arguments.second]
    before_reports = [profile_report_data(read_profile_capture(path), getattr(arguments, "budget_ms", None)) for path in before_paths]
    after_reports = [profile_report_data(read_profile_capture(path), getattr(arguments, "budget_ms", None)) for path in after_paths]
    if len(before_reports) == 1 and len(after_reports) == 1:
        rows = profile_compare_rows(before_reports[0], after_reports[0])
    else:
        def side_rows(reports):
            tables = [profile_compare_rows(report, report) for report in reports]
            keys = [(row["section"], row["name"]) for row in tables[0]]
            merged = {}
            for key in keys:
                values = []
                unit, direction = "", "down"
                for table in tables:
                    found = next((row for row in table if (row["section"], row["name"]) == key), None)
                    if found and found.get("a") is not None:
                        values.append(found["a"])
                        unit, direction = found.get("unit", ""), found.get("direction", "down")
                merged[key] = (sum(values) / len(values) if values else None, unit, direction)
            return merged
        left, right = side_rows(before_reports), side_rows(after_reports)
        rows = []
        for key in list(left) + [key for key in right if key not in left]:
            a = left[key][0] if key in left else None
            b = right[key][0] if key in right else None
            unit = (left.get(key) or right.get(key))[1]
            direction = (left.get(key) or right.get(key))[2]
            rows.append({"section": key[0], "name": key[1], "a": a, "b": b, "unit": unit, "direction": direction})
    noise = float(getattr(arguments, "noise", 5.0) or 5.0) / 100.0
    verdict = profile_compare_verdict(rows, noise)
    option_sets = [tuple(report.get("capturedWith") or []) for report in before_reports + after_reports]
    if len(set(option_sets)) > 1:
        warning = ("warning: the captures were taken with different options ("
                   + "; ".join(", ".join(options) or "always" for options in sorted(set(option_sets))) + ")")
        print(warning, file=sys.stderr)
    failures = []
    for spec in getattr(arguments, "expect", None) or []:
        rule = profile_parse_expect(spec)
        label, actual, unit = profile_expect_values(after_reports[-1], rule)
        holds = profile_expect_holds(actual, rule["op"], rule["value"])
        item = {"expect": spec, "metric": label, "actual": actual, "op": rule["op"], "expected": rule["value"], "unit": unit,
                "passed": holds}
        if not holds:
            failures.append(item)
    if getattr(arguments, "fail_on_regression", False):
        for row in rows:
            if row.get("status") == "regressed" and profile_key_regression(row):
                percent = (row["b"] - row["a"]) / abs(row["a"]) * 100.0
                failures.append({"regression": f"{row['section']}:{row['name']}", "a": row["a"], "b": row["b"],
                                 "percent": percent, "unit": row.get("unit", "")})
    if getattr(arguments, "json", False):
        print(json.dumps(rows, indent=2))
        if not getattr(arguments, "quiet", False):
            print(verdict["summary"], file=sys.stderr)
    else:
        print(f"{' -> '.join(before_paths)} -> {' -> '.join(after_paths)}")
        print(verdict["summary"])
        section = None
        for row in rows:
            if row["section"] != section:
                section = row["section"]
                print(f"{section}:")
            shown = [("-" if value is None else f"{value:.2f}{row['unit'] and ' ' + row['unit']}") for value in (row["a"], row["b"])]
            change = ""
            if row["a"] is not None and row["b"] is not None:
                change = f"{row['b'] - row['a']:+.2f}" + (f" ({(row['b'] - row['a']) / row['a'] * 100:+.0f}%)" if row["a"] else "")
            status = row.get("status", "")
            print(f"  {row['name']}: {shown[0]} -> {shown[1]}  {change}  {status}".rstrip())
    for item in failures:
        if "expect" in item:
            actual_text = "missing" if item["actual"] is None else f"{item['actual']:.2f}"
            print(f"xodk: check failed: expected {item['metric']} {item['op']} {item['expected']:g} {item['unit']}, got {actual_text}",
                  file=sys.stderr)
        else:
            print(f"xodk: regression: {item['regression']} {item['a']:.2f} -> {item['b']:.2f} ({item['percent']:+.0f}%)",
                  file=sys.stderr)
    if failures:
        if getattr(arguments, "quiet", False):
            print(json.dumps({"verdict": verdict["summary"], "failures": failures}), file=sys.stderr)
        sys.exit(1)


def profile_check_failures(report, arguments):
    """The limits a capture fails: --max-frame-ms on frames.longestMilliseconds, --p99-ms on
    frames.p99Milliseconds, --max-over-budget on frames.overBudget, --span NAME=MS on a span's inclusive milliseconds a
    frame, and --counter NAME=VALUE on a counter's last value. Each failure is a dict for the JSON output."""
    failures = []
    frames = report["frames"]

    def over(limit, actual, maximum, name=None, unit=None):
        item = {"limit": limit, "actual": actual, "maximum": maximum}
        if name is not None:
            item["name"] = name
        if unit is not None:
            item["unit"] = unit
        failures.append(item)

    if getattr(arguments, "max_frame_ms", None) is not None and frames["longestMilliseconds"] > arguments.max_frame_ms:
        over("max-frame-ms", frames["longestMilliseconds"], arguments.max_frame_ms, unit="ms")
    if getattr(arguments, "p99_ms", None) is not None and frames["p99Milliseconds"] > arguments.p99_ms:
        over("p99-ms", frames["p99Milliseconds"], arguments.p99_ms, unit="ms")
    if getattr(arguments, "max_over_budget", None) is not None and frames["overBudget"] > arguments.max_over_budget:
        over("max-over-budget", frames["overBudget"], arguments.max_over_budget)
    frame_count = max(frames["count"], 1)
    for spec in getattr(arguments, "span", None) or []:
        name, equals, raw = spec.rpartition("=")
        if not equals or not name:
            fail(f"span limit {spec!r}: give NAME=MS")
        try:
            maximum = float(raw)
        except ValueError:
            fail(f"span limit {spec!r}: {raw!r} is not a number of milliseconds")
        entry = report["spans"].get(name)
        if entry is None:
            failures.append({"limit": "span", "name": name, "actual": None, "maximum": maximum, "unit": "ms/frame"})
            continue
        actual = entry["milliseconds"] / frame_count
        if actual > maximum:
            over("span", actual, maximum, name=name, unit="ms/frame")
    for spec in getattr(arguments, "counter", None) or []:
        name, equals, raw = spec.rpartition("=")
        if not equals or not name:
            fail(f"counter limit {spec!r}: give NAME=VALUE")
        try:
            maximum = float(raw)
        except ValueError:
            fail(f"counter limit {spec!r}: {raw!r} is not a number")
        entry = report["counters"].get(name)
        if entry is None:
            failures.append({"limit": "counter", "name": name, "actual": None, "maximum": maximum})
            continue
        actual = entry["last"]
        if actual > maximum:
            over("counter", actual, maximum, name=name)
    return failures


def has_check_limits(arguments):
    return any([getattr(arguments, "max_frame_ms", None) is not None, getattr(arguments, "p99_ms", None) is not None,
                getattr(arguments, "max_over_budget", None) is not None, getattr(arguments, "span", None),
                getattr(arguments, "counter", None)])


def profile_check_regressions(report, baseline, maximum_percent):
    """The key rows (profile_key_regression) that regressed from the baseline beyond maximum_percent of its value."""
    failures = []
    noise = maximum_percent / 100.0
    for row in profile_compare_rows(baseline, report):
        if profile_row_change(row, noise) == "regressed" and profile_key_regression(row):
            failures.append({"limit": "max-regression", "section": row["section"], "name": row["name"],
                             "actual": row["b"], "baseline": row["a"], "maximum": maximum_percent, "unit": "%"})
    return failures


# The keys of profile_limits.json (sdk/docs/profiler/reference/capture_options.md, "The limits file").
PROFILE_LIMITS_KEYS = ("budgetMs", "maxFrameMs", "p99Ms", "maxOverBudget", "span", "counter", "baseline", "maxRegressionPercent")


def profile_resolve_check_limits(arguments, capture):
    """Resolves check limits from the command line, then profile_limits.json in the title's folder or cwd. With no
    limits at all, checks that no more than the first frame is over budget."""
    explicit = has_check_limits(arguments) or getattr(arguments, "baseline", None) is not None
    limits = {}
    limits_path = None
    if getattr(arguments, "limits", None):
        limits_path = pathlib.Path(arguments.limits)
        if not limits_path.is_file():
            fail(f"--limits {arguments.limits}: no such file")
    else:
        candidates = []
        if capture.get("titleFolder"):
            candidates.append(pathlib.Path(capture["titleFolder"]) / "profile_limits.json")
        candidates.append(pathlib.Path("profile_limits.json"))
        limits_path = next((path for path in candidates if path.is_file()), None)
    if limits_path is not None and limits_path.is_file():
        try:
            limits = json.loads(limits_path.read_text())
        except (OSError, ValueError) as error:
            fail(f"{limits_path}: {error}")
        if not isinstance(limits, dict):
            fail(f"{limits_path}: the limits file is a JSON object")
        unknown = sorted(set(limits) - set(PROFILE_LIMITS_KEYS))
        if unknown:
            fail(f"{limits_path}: unknown key {', '.join(unknown)}; the keys are {', '.join(PROFILE_LIMITS_KEYS)}")
    def pick(cli_key, file_key, default=None):
        value = getattr(arguments, cli_key, None)
        if value is None:
            value = limits.get(file_key, default)
        return value
    spans = list(getattr(arguments, "span", None) or [])
    file_spans = limits.get("span") or {}
    if isinstance(file_spans, dict):
        spans += [f"{name}={value}" for name, value in file_spans.items()]
    elif isinstance(file_spans, list):
        spans += [str(item) for item in file_spans]
    counters = list(getattr(arguments, "counter", None) or [])
    file_counters = limits.get("counter") or {}
    if isinstance(file_counters, dict):
        counters += [f"{name}={value}" for name, value in file_counters.items()]
    elif isinstance(file_counters, list):
        counters += [str(item) for item in file_counters]
    max_regression = getattr(arguments, "max_regression", None)
    if max_regression is None:
        max_regression = limits.get("maxRegressionPercent", 5.0)
    if isinstance(max_regression, str):
        max_regression = float(max_regression.rstrip("%"))
    resolved = argparse.Namespace(
        max_frame_ms=pick("max_frame_ms", "maxFrameMs"),
        p99_ms=pick("p99_ms", "p99Ms"),
        max_over_budget=pick("max_over_budget", "maxOverBudget"),
        span=spans, counter=counters,
        budget_ms=pick("budget_ms", "budgetMs"),
        baseline=getattr(arguments, "baseline", None) or limits.get("baseline"),
        max_regression=float(max_regression) if max_regression is not None else 5.0)
    if resolved.baseline and not explicit and limits_path is not None and not (limits_path.parent / resolved.baseline).is_file() \
            and not pathlib.Path(resolved.baseline).is_file() and limits_path.parent != pathlib.Path("."):
        pass
    has_any = (resolved.max_frame_ms is not None or resolved.p99_ms is not None or resolved.max_over_budget is not None
               or resolved.span or resolved.counter or resolved.baseline)
    if not has_any:
        resolved.max_over_budget = 1
    resolved.budget_ms = resolved.budget_ms if resolved.budget_ms is not None else getattr(arguments, "budget_ms", None)
    resolved.limits_path = limits_path
    return resolved


def profile_check(arguments):
    """Prints the limits a capture fails as JSON (with a short human line on standard error); exit 0 when all pass,
    1 when a limit or baseline regression fails."""
    capture = read_profile_capture(arguments.capture)
    resolved = profile_resolve_check_limits(arguments, capture)
    report = profile_report_data(capture, resolved.budget_ms)
    failures = profile_check_failures(report, resolved)
    if resolved.baseline:
        baseline_path = pathlib.Path(resolved.baseline)
        if not baseline_path.is_file() and resolved.limits_path is not None:
            candidate = resolved.limits_path.parent / resolved.baseline
            if candidate.is_file():
                baseline_path = candidate
        baseline = profile_report_data(read_profile_capture(baseline_path), resolved.budget_ms)
        failures += profile_check_regressions(report, baseline, resolved.max_regression)
    print(json.dumps(failures))
    if failures:
        names = ", ".join(item.get("name") or item.get("limit", "limit") for item in failures)
        print(f"xodk: check failed: {len(failures)} limit(s): {names}", file=sys.stderr)
        sys.exit(1)
    print("xodk: check passed", file=sys.stderr)


def profile_export_chrome(capture):
    """The capture as Chrome trace events (also opened by Perfetto's viewer): span and wait begin/end events per thread,
    counter events, instant mark events, and thread name metadata, times in microseconds from the capture's start."""
    events = capture.get("events") or []
    cycles_per_second = capture.get("cyclesPerSecond") or 1
    first = events[0][1] if events else 0

    def microseconds(time_):
        return round((time_ - first) / cycles_per_second * 1000000.0)

    names = capture.get("names") or []
    label = profile_thread_labeler(capture, profile_thread_names(capture))
    threads, thread_ids = [], {}

    def tid(thread):
        if thread not in thread_ids:
            thread_ids[thread] = len(thread_ids) + 1
            threads.append(thread)
        return thread_ids[thread]

    trace = []
    stacks = {}
    for event in events:
        sequence, time_, thread, kind, name_index, value, extra = event
        kind_name = PROFILE_EVENT_TYPES.get(kind, "?")
        name = names[name_index] if 0 <= name_index < len(names) else ""
        if kind_name in ("begin", "wait_begin", "block_begin"):
            if kind_name == "block_begin":
                name = "blocked: " + (PROFILE_BLOCK_KINDS[extra] if 0 <= extra < len(PROFILE_BLOCK_KINDS) else "other")
            stacks.setdefault(thread, []).append((name, time_, "wait" if kind_name == "wait_begin" else
                                                  "block" if kind_name == "block_begin" else "span"))
        elif kind_name in ("end", "wait_end", "block_end"):
            stack = stacks.get(thread)
            if not stack:
                continue
            opened, started, category = stack.pop()
            args = {"category": category}
            if kind_name == "end" and value:
                args["value"] = value
            trace.append({"name": opened, "cat": category, "ph": "B", "ts": microseconds(started), "pid": 0, "tid": tid(thread),
                          "args": args})
            trace.append({"name": opened, "cat": category, "ph": "E", "ts": microseconds(time_), "pid": 0, "tid": tid(thread)})
        elif kind_name == "count":
            trace.append({"name": name, "cat": "counter", "ph": "C", "ts": microseconds(time_), "pid": 0, "tid": tid(thread),
                          "args": {name: value}})
        elif kind_name == "mark":
            trace.append({"name": name, "cat": "mark", "ph": "i", "s": "t", "ts": microseconds(time_), "pid": 0, "tid": tid(thread),
                          "args": {"value": value}})
    for thread in profile_thread_names(capture).keys():
        if thread not in thread_ids:
            tid(thread)
    metadata = [{"name": "process_name", "ph": "M", "pid": 0, "args": {"name": capture.get("title") or "XODK"}}]
    for thread in threads:
        metadata.append({"name": "thread_name", "ph": "M", "pid": 0, "tid": thread_ids[thread], "args": {"name": label(thread)}})
    trace.sort(key=lambda item: (item["ts"], 0 if item["ph"] in ("M", "B") else 1))
    return json.dumps({"traceEvents": metadata + trace, "displayTimeUnit": "ms"}, indent=1)


def profile_stack_frames(capture, stack_index):
    """A sample's stack as [(function, location)] innermost first, from frameStacks/codeFrames when present else stacks."""
    cpu = capture.get("cpuSamples") or {}
    names = capture.get("names") or []
    if cpu.get("frameStacks") is not None and capture.get("codeFrames") is not None:
        result = []
        for code_index in cpu["frameStacks"][stack_index]:
            function_index, location_index, _kind = capture["codeFrames"][code_index]
            result.append((names[function_index] if function_index < len(names) else "?",
                           names[location_index] if location_index < len(names) else ""))
        return result
    return [(names[index] if index < len(names) else "?", "") for index in cpu["stacks"][stack_index]]


def profile_export_speedscope(capture):
    """The CPU samples as speedscope's sampled-profile JSON: one profile per thread, frames with function and source
    line, stacks from root (outermost) to leaf, weights 1000 / hz milliseconds."""
    cpu = capture.get("cpuSamples")
    if not cpu or not cpu.get("samples"):
        fail("the capture has no CPU samples: capture with --samples")
    samples = cpu["samples"]
    weight = 1000.0 / cpu.get("hz", 1000) if cpu.get("hz", 1000) > 0 else 1.0
    frames, frame_ids = [], {}

    def frame_id(function, location):
        file_name, line = "", None
        if location:
            prefix, sep, suffix = location.rpartition(":")
            if sep and suffix.isdigit():
                file_name, line = prefix, int(suffix)
            else:
                file_name = location
        key = (function, file_name, line)
        if key not in frame_ids:
            frame = {"name": function}
            if file_name:
                frame["file"] = file_name
            if line is not None:
                frame["line"] = line
            frame_ids[key] = len(frames)
            frames.append(frame)
        return frame_ids[key]

    label = profile_thread_labeler(capture, profile_thread_names(capture))
    per_thread = {}
    order = []
    for _time, thread, stack_index in samples:
        if thread not in per_thread:
            per_thread[thread] = []
            order.append(thread)
        stack = profile_stack_frames(capture, stack_index)
        per_thread[thread].append([frame_id(function, location) for function, location in reversed(stack)])
    profiles = []
    for thread in order:
        stacks = per_thread[thread]
        profiles.append({"type": "sampled", "name": label(thread), "unit": "milliseconds", "startValue": 0,
                         "endValue": len(stacks) * weight, "samples": stacks, "weights": [weight] * len(stacks)})
    return json.dumps({"$schema": "https://www.speedscope.app/file-format-schema.json",
                       "shared": {"frames": frames}, "profiles": profiles, "activeProfileIndex": 0,
                       "exporter": "xodk profile export"}, indent=1)


def profile_export_folded(capture):
    """One line per stack with its sample count, for flame-graph tools: frames from root (outermost) to leaf, separated
    by semicolons, as `function (file:line)`."""
    cpu = capture.get("cpuSamples")
    if not cpu or not cpu.get("samples"):
        fail("the capture has no CPU samples: capture with --samples")
    counts = {}
    for _time, _thread, stack_index in cpu["samples"]:
        labels = []
        for function, location in reversed(profile_stack_frames(capture, stack_index)):
            labels.append(f"{function} ({location})" if location else function)
        text = ";".join(labels)
        counts[text] = counts.get(text, 0) + 1
    return "".join(f"{text} {count}\n" for text, count in sorted(counts.items()))


def profile_export(arguments):
    """Writes a capture as Chrome trace JSON, speedscope JSON or folded stacks."""
    capture = read_profile_capture(arguments.capture)
    if arguments.format == "chrome":
        text = profile_export_chrome(capture)
    elif arguments.format == "speedscope":
        text = profile_export_speedscope(capture)
    else:
        text = profile_export_folded(capture)
    if arguments.out:
        pathlib.Path(arguments.out).write_text(text)
        say(f"exported {arguments.format} to {arguments.out}")
    else:
        sys.stdout.write(text + ("" if text.endswith("\n") else "\n"))


def profile_disassemble_data(capture, function_name, symbols=None):
    """A function disassembled from main.exe with llvm-objdump, with the CPU samples and counter deltas that landed
    on each instruction and source line. At 1 ms sampling the per-instruction figures are statistical."""
    cpu = capture.get("cpuSamples") or {}
    if not cpu.get("samples"):
        fail("the capture has no CPU samples: capture with --samples")
    if symbols is None:
        folder = pathlib.Path(capture.get("titleFolder") or ".")
        for candidate in (folder / "build" / "bin" / "main.exe", folder / "build" / "debug" / "bin" / "main.exe"):
            if candidate.is_file():
                symbols = candidate
                break
    if symbols is None or not pathlib.Path(symbols).is_file():
        fail("no main.exe for the disassembly: pass --symbols FILE")
    symbols = pathlib.Path(symbols)
    code = TitleCode(str(symbols))
    containing = function_name
    try:
        index = code.function_names.index(function_name)
    except ValueError:
        matches = [i for i, name in enumerate(code.function_names) if name.endswith(function_name) or function_name in name]
        if matches:
            index = matches[0]
        else:
            # An inlined function (its name comes from the line tables): find the symbol that contains one of its
            # sampled instruction pointers, and disassemble that symbol, its lines naming the inlined function.
            eips = cpu.get("eips") or []
            code.locate({eip for eip in eips if code.in_code(eip)})
            index = None
            for eip in eips:
                if not code.in_code(eip):
                    continue
                described = code.describe(eip, False)
                if any(frame[0] == function_name or frame[0].endswith(function_name) for frame in described):
                    containing = code.function_of(eip)
                    index = code.function_names.index(containing)
                    break
            if index is None:
                fail(f"no function {function_name!r} in {symbols} or the capture's sampled addresses")
    start = code.function_starts[index]
    end = code.function_starts[index + 1] if index + 1 < len(code.function_starts) else code.text_start + len(code.text)
    try:
        listing = subprocess.run([str(code.tools / "llvm-objdump"), "-d", "--no-show-raw-insn", f"--start-address=0x{start:x}",
                                  f"--stop-address=0x{end:x}", str(symbols)], capture_output=True, text=True, timeout=120).stdout
    except (OSError, subprocess.TimeoutExpired) as error:
        fail(f"llvm-objdump could not read {symbols}: {error}")
    instructions = []
    for line in listing.splitlines():
        match = re.match(r"^\s*([0-9a-fA-F]+):\s+(.+?)\s*$", line)
        if match:
            instructions.append({"address": int(match.group(1), 16), "instruction": match.group(2)})
    if not instructions:
        fail(f"llvm-objdump gave no instructions for {function_name} (0x{start:08x}..0x{end:08x})")
    eips = cpu.get("eips") or []
    samples = cpu.get("samples") or []
    have_eips = len(eips) == len(samples) and len(eips) > 0
    sample_counts = {}
    counter_sums = {}
    counters_data = cpu.get("counters")
    deltas = counters_data.get("deltas") if counters_data else None
    for sample_index, eip in enumerate(eips if have_eips else []):
        if start <= eip < end:
            sample_counts[eip] = sample_counts.get(eip, 0) + 1
            if deltas is not None and sample_index < len(deltas):
                pair = counter_sums.setdefault(eip, [0, 0])
                pair[0] += deltas[sample_index][0]
                pair[1] += deltas[sample_index][1]
    addresses = [item["address"] for item in instructions]
    code.locate(set(addresses))
    for item in instructions:
        described = code.describe(item["address"], False)
        function, location, _kind = described[0] if described else (function_name, "", TitleCode.OTHER)
        item["function"] = function
        item["line"] = f"{function} ({location})" if location else function
        item["samples"] = sample_counts.get(item["address"], 0)
        if item["address"] in counter_sums:
            item["counters"] = counter_sums[item["address"]]
    inlined = containing != function_name
    if inlined:
        matching = [item for item in instructions if item["function"] == function_name]
        if matching:
            instructions = matching
    lines_by_text = {}
    line_order = []
    for item in instructions:
        location = item["line"]
        if location and location not in lines_by_text:
            lines_by_text[location] = {"line": location, "samples": 0, **({"counters": [0, 0]} if deltas is not None else {})}
            line_order.append(location)
        if location:
            entry = lines_by_text[location]
            entry["samples"] += item["samples"]
            if "counters" in entry and "counters" in item:
                entry["counters"][0] += item["counters"][0]
                entry["counters"][1] += item["counters"][1]
    result = {"function": function_name, "containingFunction": containing, "inlined": inlined,
              "start": f"0x{start:08x}", "end": f"0x{end:08x}", "symbols": str(symbols),
              "statistical": True, "samplingMilliseconds": 1000.0 / cpu.get("hz", 1000),
              "samples": sum(item["samples"] for item in instructions), "capturedSamples": len(samples),
              "hasInstructionPointers": have_eips, "instructions": [
                  {"address": f"0x{item['address']:08x}", "instruction": item["instruction"], "line": item["line"],
                   "samples": item["samples"], **({"counters": item["counters"]} if "counters" in item else {})}
                  for item in instructions],
              "lines": [lines_by_text[location] for location in line_order]}
    if counters_data:
        result["counters"] = list(counters_data.get("events", []))
    return result


def profile_disassemble(arguments):
    """Prints a function's disassembly with its CPU samples and counter deltas (JSON with --json)."""
    capture = read_profile_capture(arguments.capture)
    data = profile_disassemble_data(capture, arguments.function, arguments.symbols)
    if arguments.json:
        print(json.dumps(data, indent=2))
        return
    print(f"{data['function']} ({data['start']}..{data['end']}): {data['samples']} of {data['capturedSamples']} samples; "
          f"1 ms sampling: per-instruction figures are statistical")
    if not data["hasInstructionPointers"]:
        print("  (the capture has no per-sample instruction pointers: capture with this host tool's --samples)")
    counters = data.get("counters")
    print("  address     samples" + (f"  {counters[0]:>14} {counters[1]:>14}" if counters else "") + "  source / instruction")
    for item in data["instructions"]:
        counter_text = ""
        if counters and "counters" in item:
            counter_text = f"  {item['counters'][0]:14d} {item['counters'][1]:14d}"
        print(f"  {item['address']} {item['samples']:7d}{counter_text}  {item['line']}: {item['instruction']}")
    if data["lines"]:
        print("  by source line:")
        for entry in data["lines"]:
            counter_text = f", {entry['counters'][0]} / {entry['counters'][1]}" if "counters" in entry else ""
            print(f"    {entry['line']}: {entry['samples']} samples{counter_text}")


def profile_text_table(headers, rows, limit=None, note_more=None):
    """An aligned plain-text table, widest first, at most limit rows, lines within 100 columns."""
    if limit is not None and len(rows) > limit:
        rows = rows[:limit]
    cells = [[str(cell) for cell in row] for row in rows]
    widths = [len(str(header)) for header in headers]
    for row in cells:
        for index, cell in enumerate(row):
            widths[index] = max(widths[index], len(cell))
    def line(cells_):
        return "  " + "  ".join(cell.ljust(widths[index]) if index < len(cells_) - 1 else cell for index, cell in enumerate(cells_)).rstrip()
    result = [line([str(header) for header in headers]), "  " + "  ".join("-" * width for width in widths)]
    result += [line(row) for row in cells]
    if limit is not None and note_more is not None and note_more > len(cells):
        result.append(f"  ({note_more - len(cells)} more, see --json or the view)")
    return result


def profile_report_summary(report):
    """A few kilobytes of report for an agent's first read: version, verdict, capture quality, top five findings and
    the top five spans, functions and lines, each with its per-frame value."""
    frames = report["frames"]
    cpu = report.get("cpu") or {}
    count = max(frames.get("count", 0), 1)
    hz = cpu.get("hz") or 1000
    findings = report.get("findings", [])
    return {
        "reportVersion": report.get("reportVersion", PROFILE_REPORT_VERSION),
        "title": report.get("title", ""), "console": report.get("console", ""), "seconds": report.get("seconds", 0.0),
        "verdict": report.get("verdict"),
        "captureQuality": report.get("captureQuality"),
        "findings": findings[:5], "totalFindings": len(findings),
        "frames": {key: frames.get(key) for key in ("count", "counted", "averageMilliseconds", "longestMilliseconds", "budgetMs",
                                                     "budgetSource", "overBudget", "p99Milliseconds", "measured")},
        "topSpans": [{"name": name, "calls": entry.get("calls"), "milliseconds": entry.get("milliseconds"),
                      "msPerFrame": entry.get("msPerFrame"), "selfMilliseconds": entry.get("selfMilliseconds"),
                      "selfMsPerFrame": entry.get("selfMsPerFrame"), "longestMilliseconds": entry.get("longestMilliseconds")}
                     for name, entry in sorted((report.get("spans") or {}).items(), key=lambda item: -item[1].get("selfMilliseconds", 0))[:5]],
        "topFunctions": [dict(entry, msPerFrame=entry.get("samples", 0) * 1000.0 / hz / count) for entry in cpu.get("self", [])[:5]],
        "topLines": [dict(entry, msPerFrame=entry.get("milliseconds")) for entry in (cpu.get("titleLines") or [])[:5]],
    }


def profile_report(arguments):
    """Prints what a .xprof capture says: text for people, --json for agents and scripts."""
    try:
        capture = json.loads(pathlib.Path(arguments.capture).read_text())
    except (OSError, ValueError) as error:
        fail(f"{arguments.capture}: {error}")
    if capture.get("format") != "xodk-profile":
        fail(f"{arguments.capture} is not an XODK profile capture")
    report = profile_report_data(capture, arguments.budget_ms)
    if arguments.json:
        print(json.dumps(profile_report_summary(report) if arguments.summary else report, indent=2))
        return
    frames = report["frames"]
    thread_names = list((report.get("threadNames") or {}).values())
    verdict = report.get("verdict") or {}
    findings = report.get("findings") or []
    captured_with = report.get("capturedWith") or []
    print(f"{report['title'] or 'unknown title'} on {report['console'] or 'unknown console'}: {report['seconds']:.2f} s, "
          f"{frames['count']} frames, threads: {report['threads']}" + (f" ({', '.join(thread_names)})" if thread_names else "")
          + (", captured with: " + ", ".join(captured_with) if captured_with else ""))
    print(f"Verdict: {verdict.get('summary', 'no verdict')}")
    print(f"Trust:   {verdict.get('trustSummary', 'unknown')}")
    quality_findings = [finding for finding in findings if finding.get("category") == "capture"]
    if quality_findings:
        print("Capture quality:")
        for finding in quality_findings:
            print(f"  {finding['severity'].upper():5}  {finding['summary']}")
    performance = [finding for finding in findings if finding.get("category") != "capture"]
    if performance:
        print("Findings (ms a frame they cost):")
        for index, finding in enumerate(performance, 1):
            cost = f"{finding['costMsPerFrame']:.2f} ms" if finding["costMsPerFrame"] > 0 else "     -"
            where = finding.get("where") or []
            place = f"  {where[0]}" if where else ""
            print(f" {index:2d}. {cost:>8}  {finding['severity'].upper():6}  {finding['summary']}{place}")
            for site in (finding.get("sites") or [])[:4]:
                amount = f"{site['costMs']:.2f} ms" if site.get("costMs", 0) > 0 else site.get("note", "")
                print(f"      {site['site']}: {amount}" if amount else f"      {site['site']}")
            if len(finding.get("sites") or []) > 4:
                print(f"      and {len(finding['sites']) - 4} more call sites")
            if finding.get("captureMore"):
                print(f"      captureMore: {finding['captureMore']}")
        print(f"Next: {verdict.get('next', '')}")
    else:
        print("Findings: none.")
        if verdict.get("next"):
            print(f"Next: {verdict.get('next')}")
    if arguments.summary:
        if arguments.json:
            return
        return
    print(f"frames: average {frames['averageMilliseconds']:.2f} ms, longest {frames['longestMilliseconds']:.2f} ms, budget {frames['budgetMs']:g} ms ({frames.get('budgetSource', '')}), "
          f"over budget {frames['overBudget']} (longest run {frames['longestOverBudgetRun']})")
    print(f"  p50 {frames['p50Milliseconds']:.2f} ms, p90 {frames['p90Milliseconds']:.2f} ms, p95 {frames['p95Milliseconds']:.2f} ms, "
          f"p99 {frames['p99Milliseconds']:.2f} ms")
    for row in report.get("threadsTable", []):
        if row.get("kernelMilliseconds") is not None:
            # An unnamed thread's name is already "thread" and its address.
            label = row["name"] if row["name"] == f"thread {row['thread']:08x}" else f"thread {row['name']} (0x{row['thread']:08x})"
            print(f"  {label}: state {row['state']}, priority {row['priority']}, "
                  f"{row['switches']} switches, {row['kernelMilliseconds']} ms in the kernel during the capture")
    switches = report.get("switches")
    if switches:
        print(f"switches: {switches['count']} thread switches")
        if switches["cpu"]:
            print("  CPU time by thread: " + ", ".join(f"{entry['thread']} {entry['milliseconds']:.1f} ms ({entry['share'] * 100:.1f}%)"
                                                        for entry in switches["cpu"][:8]))
        if switches["preemptions"]:
            print("  preempted by: " + ", ".join(f"{entry['from']} -> {entry['to']} {entry['count']}x, {entry['milliseconds']:.1f} ms"
                                                   for entry in switches["preemptions"][:6]))
        if switches["ready"]:
            print("  ready before running: " + ", ".join(f"{entry['thread']} {entry['milliseconds']:.1f} ms"
                                                          for entry in switches["ready"][:8]))
    if frames.get("blanks"):
        print("  vertical blanks per frame: " + ", ".join(f"{count}: {number}" for count, number in enumerate(frames["blanks"]) if number))
    for frame in frames["slowest"][:5]:
        print(f"  frame {frame['frame']}: {frame['milliseconds']:.2f} ms at {frame['at'] / 1000:.2f} s")
    for frame in frames.get("measured") or []:
        print(f"  frame {frame['frame']}: {frame['milliseconds']:.2f} ms at {frame['at'] / 1000:.2f} s, measured draw by draw: "
              f"its length is the profiler's, so it is not in the numbers above")
    gaps = report.get("gaps") or []
    if gaps:
        shown = ", ".join(f"{first}..{last}" for first, last in gaps[:8])
        print(f"gaps: {len(gaps)} stretches of events could not be fetched ({shown}{', ...' if len(gaps) > 8 else ''})")
    gpu = report["gpu"]
    if gpu["frames"]:
        print(f"gpu: average {gpu['averageMilliseconds']:.2f} ms, longest {gpu['longestMilliseconds']:.2f} ms ({gpu['frames']} frames)")
        for name, entry in gpu["passes"].items():
            print(f"  {name}: {entry['averageMilliseconds']:.2f} ms (longest {entry['longestMilliseconds']:.2f})")
    elif frames["count"] and "xemu" not in str(report.get("console") or "").lower():
        print("gpu: no frame or pass times: an OpenGL title records them while its frame statistics run "
              "(gl::CreateFrameStatistics)")
    count = max(frames["count"], 1)
    spans_sorted = sorted(report["spans"].items(), key=lambda item: -item[1].get("selfMsPerFrame", 0.0))
    if spans_sorted:
        print("spans by self time (per frame):")
        span_rows = [[name, f"{entry['calls'] / count:.1f}", f"{entry['selfMilliseconds'] / count:.2f}",
                      f"{entry['milliseconds'] / count:.2f}", f"{entry['longest']:.2f}"] for name, entry in spans_sorted]
        for line in profile_text_table(["span", "calls", "self ms", "inclusive ms", "longest ms"], span_rows, 10, len(span_rows)):
            print(line)
    if report["waits"]:
        print("GPU waits (per frame):")
        wait_rows = [[name, f"{entry['calls'] / count:.1f}", f"{entry['milliseconds'] / count:.2f}", f"{entry['longest']:.2f}"]
                     for name, entry in report["waits"].items()]
        for line in profile_text_table(["wait", "calls", "total ms", "longest ms"], wait_rows, 10, len(wait_rows)):
            print(line)
    for name, entry in report["counters"].items():
        print(f"counter {name}: {entry['lowest']} to {entry['highest']}, last {entry['last']}")
    for name, times in report["marks"].items():
        print(f"mark {name}: {times}")
    audio = report.get("audio")
    if audio:
        parts = []
        if audio.get("voicesInUse"):
            voices = audio["voicesInUse"]
            parts.append(f"voices in use max {voices['max']} of {audio.get('voicesTotal') or '?'} (average {voices['average']:.1f})")
        if audio.get("streamBufferedMilliseconds"):
            buffered = audio["streamBufferedMilliseconds"]
            parts.append(f"stream buffered {buffered['min']} to {buffered['max']} ms (average {buffered['average']:.1f})")
        if audio.get("dspLoadPermille"):
            load = audio["dspLoadPermille"]
            parts.append(f"DSP load max {load['max'] / 10:.1f}% (average {load['average'] / 10:.1f}%)")
        if audio.get("dryMarks"):
            parts.append(f"{audio['dryMarks']} stream dry marks")
        if parts:
            print("audio: " + ", ".join(parts))
    draws = report["draws"]
    if draws["count"]:
        print(f"draw calls: {draws['perFrame']:.1f}/frame, {draws['averageMicroseconds']:.1f} µs/draw CPU, {draws['elementsPerDraw']:.0f} elements/draw, "
              f"{draws['stagedKilobytesPerFrame']:.1f} KB/frame of client arrays staged")
        part_total = draws["averageMicroseconds"] or 1.0
        part_rows = [[name, f"{value:.1f}", f"{value / part_total * 100:.0f}%"] for name, value in sorted(draws["parts"].items(), key=lambda item: -item[1])
                     if value / part_total >= 0.02]
        if part_rows:
            print("  CPU cost per draw (µs, share):")
            for line in profile_text_table(["part", "µs", "share"], part_rows, 10, len(part_rows)):
                print("  " + line)
        if draws["groupsSent"]:
            print("  state groups sent: " + ", ".join(f"{name} {share * 100:.0f}%" for name, share in list(draws["groupsSent"].items())[:8]))
        if draws["bySite"]:
            print("  by call site (per frame):")
            site_rows = [[f"{entry['draws']:.1f}", f"{entry['microsecondsPerFrame'] / 1000:.2f}", f"{entry['averageMicroseconds']:.1f}",
                          entry["site"]] for entry in draws["bySite"]]
            for line in profile_text_table(["draws", "CPU ms", "µs/draw", "call site"], site_rows, 10, len(site_rows)):
                print("  " + line)
    cpu = report["cpu"]
    if cpu["samples"]:
        print(f"CPU samples: {cpu['samples']} at {cpu['hz']} Hz" + (f", {cpu['dropped']} dropped" if cpu["dropped"] else "") + "; "
              + ", ".join(f"{name} {number}" for name, number in cpu["threads"].items()))
        if cpu.get("levels"):
            print("  time by level: " + ", ".join(f"{name} {entry['share'] * 100:.1f}% ({entry['samples']})"
                                                   for name, entry in cpu["levels"].items()))
        print("  functions by self time:")
        for entry in cpu["self"][:15]:
            print(f"    {entry['share'] * 100:5.1f}%  {entry['function']}")
        print("  functions by inclusive time:")
        for entry in cpu["total"][:15]:
            print(f"    {entry['share'] * 100:5.1f}%  {entry['function']}")
        print("  main thread call tree (inclusive ms/frame, self ms/frame, share):")

        def print_calls(node, depth):
            for child in node["children"]:
                if child["share"] < 0.02 or depth > 8:
                    continue
                print(f"    {'  ' * depth}{child['totalMilliseconds']:6.2f} ms {child['selfMilliseconds']:6.2f} ms {child['share'] * 100:5.1f}%  "
                      f"{child['function']}")
                print_calls(child, depth + 1)

        print_calls(cpu["callTree"], 0)
        if cpu.get("titleLines"):
            print("  title source lines, inclusive (ms/frame, % of thread):")
            for entry in cpu["titleLines"][:12]:
                print(f"    {entry['milliseconds']:6.2f} ms {entry['share'] * 100:5.1f}%  {entry['line']}" + ("" if entry["thread"] == "main thread"
                                                                                                          else f"  [{entry['thread']}]"))
            print("  hottest source lines, self (ms/frame, % of thread):")
            for entry in cpu["hottestLines"][:8]:
                print(f"    {entry['milliseconds']:6.2f} ms {entry['share'] * 100:5.1f}%  {entry['line']}" + ("" if entry["thread"] == "main thread"
                                                                                                          else f"  [{entry['thread']}]"))
        for span, entry in list(cpu["bySpan"].items())[:6]:
            print(f"  in {span} ({entry['samples']} samples): " + ", ".join(f"{item['function']} {item['samples']}" for item in entry["functions"][:5]))
    counters = cpu.get("counters")
    if counters:
        events_ = counters["events"]
        rates = counters.get("rates", {})
        if rates.get("unit") == "per 1000 instructions":
            rate_text = (f"; {rates['event']} {rates['value']:.2f} per 1,000 instructions" if rates.get("value") is not None else "")
        else:
            rate_text = "; " + ", ".join(f"{name} {value:.2f} per ms" for name, value in rates.get("values", {}).items())
        print(f"  hardware counters: {events_[0]} {counters['totals'][0]}, {events_[1]} {counters['totals'][1]} in {counters['seconds']:.2f} s{rate_text}")
        for entry in counters.get("functions", [])[:10]:
            print(f"    {entry['function']}: self {events_[0]} {entry['self'][0]}, {events_[1]} {entry['self'][1]}; "
                  f"total {events_[0]} {entry['total'][0]}, {events_[1]} {entry['total'][1]}")
        for span, entry in list(counters.get("spans", {}).items())[:10]:
            print(f"    span {span}: {entry['calls']} calls, {events_[0]} {entry['total'][0]}, {events_[1]} {entry['total'][1]}")
        if counters.get("spanPreemptionsSubtracted"):
            print(f"    other threads' counts subtracted from {counters['spanPreemptionsSubtracted']} preempted spans")
    nv2a = report.get("nv2a")
    if nv2a and nv2a.get("hardwareCheck"):
        check = nv2a["hardwareCheck"]
        if check.get("available"):
            if check.get("mismatches"):
                print(f"hardware target check: {len(check['mismatches'])} mismatch(es) between the render target records and the "
                      "GPU's tile registers (OXOS-NV2A?)")
                for mismatch in check["mismatches"]:
                    print(f"  target {mismatch['target']} tile {mismatch['tile']}: {mismatch['what']}"
                          + (f" — target {mismatch['targetValue']}, hardware {mismatch['hardwareValue']}" if "targetValue" in mismatch else ""))
            elif check.get("targetsChecked", 0):
                print(f"hardware target check: {check['targetsChecked']} render target(s) match the GPU's tile registers (OXOS-NV2A?)")
    gpu_sampling = report.get("gpuSampling")
    if gpu_sampling:
        print(f"GPU samples ({gpu_sampling['gpuSamples']} of {gpu_sampling['samples']} samples with GPU fields, "
              f"{gpu_sampling['resolutionMilliseconds']:.2f} ms resolution, {gpu_sampling['mode']} mode): "
              f"{gpu_sampling['drawSamples']} in draws ({gpu_sampling['estimatedDrawGpuMilliseconds']:.1f} ms), "
              f"{gpu_sampling['idleSamples']} idle, {gpu_sampling['otherSamples']} in other GPU work, "
              f"{gpu_sampling['busySamples']} busy")
        for title, key, columns in (
                ("by call site", "byCallSite", ("site",)),
                ("by combiner set-up", "byCombinerSetup", ("setup", "stages")),
                ("by vertex program", "byProgram", ("serial", "slots", "kind")),
                ("by pass", "byPass", ("span",))):
            rows = gpu_sampling.get(key) or []
            if rows:
                print(f"  GPU time {title} (GPU ms, share, samples, draws):")
                for row in rows[:12]:
                    label = " ".join(str(row.get(column)) for column in columns if row.get(column) is not None)
                    print(f"    {row['gpuMilliseconds']:6.2f} ms {row['share'] * 100:5.1f}%  {row['samples']:5d} samples  "
                          f"{row['draws']:4d} draws  {label}")
    blocks = report["blocks"]
    if blocks["count"]:
        print(f"blocks: {blocks['count']} waits, {blocks['milliseconds']:.1f} ms, longest {blocks['longest']:.2f} ms ("
              + ", ".join(f"{name} {entry['calls']}" for name, entry in blocks["byKind"].items()) + ")")
        print("  by call site (calls, total, longest; callers):")
        for entry in blocks["bySite"][:6]:
            print(f"    {entry['calls']} calls, {entry['milliseconds']:.1f} ms, longest {entry['longest']:.2f} ms: {entry['site']}")
            if entry["stack"]:
                print(f"      {' <- '.join(entry['stack'][:6])}")
        print("  by object: " + ", ".join(f"{entry['kind']} {entry['object'] or '-'} {entry['milliseconds']:.1f} ms"
                                          f" ({entry['calls']})" for entry in blocks["byObject"][:5]))
        print("  by thread: " + ", ".join(f"{entry['thread']} {entry['milliseconds']:.1f} ms ({entry['calls']})"
                                          for entry in blocks["byThread"][:5]))
    files = report["files"]
    if files["calls"]:
        print(f"files: {files['calls']} calls, {files['milliseconds']:.1f} ms, {files['readBytes'] / 1024:.0f} KB read, "
              f"{files['writtenBytes'] / 1024:.0f} KB written")
        for path, entry in list(files["byPath"].items())[:10]:
            print(f"  {path} [{entry['device']}]: {entry['milliseconds']:.1f} ms; {entry['opens']} opens, {entry['reads']} reads ({entry['readBytes'] / 1024:.0f} KB), "
                  f"{entry['writes']} writes ({entry['writtenBytes'] / 1024:.0f} KB), {entry['seeks']} seeks" + (f", {entry['failed']} failed"
                                                                                                                 if entry["failed"] else "")
                  + (f", seek distance {entry['seekDistanceBytes'] / 1024:.0f} KB" if entry.get("seekDistanceBytes") else "")
                  + (f", read {entry['readBytesPerSecond'] / 1024 / 1024:.2f} MB/s" if entry.get("readBytesPerSecond") else ""))
        if files.get("byDevice"):
            print("  by device: " + ", ".join(f"{name} {entry['milliseconds']:.1f} ms, {entry['readBytes'] / 1024:.0f} KB read, "
                                              f"{entry['writtenBytes'] / 1024:.0f} KB written" for name, entry in files["byDevice"].items()))
        print("  slowest file calls:")
        for call in files["slowest"][:5]:
            print(f"    {call['operation']} {call['path']}: {call['milliseconds']:.2f} ms, {call['bytes']} bytes at {call['at'] / 1000:.2f} s"
                  + (f", offset {call['offset']}" if call.get("offset") is not None else "")
                  + (f", seek {call['seekDistanceBytes']} bytes" if call.get("seekDistanceBytes") else "")
                  + (f", call site {call['from']}" if call.get("from") else ""))
        if files.get("bySite"):
            print("  file I/O by call site (calls, time, bytes; callers):")
            for entry in files["bySite"][:6]:
                print(f"    {entry['calls']} calls, {entry['milliseconds']:.1f} ms, {entry['bytes'] / 1024:.0f} KB: {entry['site']}")
                print(f"      {' <- '.join(entry['stack'][:6])}")
    allocations = report["allocations"]
    if allocations["made"]:
        print(f"allocations: {allocations['made']} during the capture ({allocations['perFrame']:.1f}/frame, {allocations['bytesMade'] / 1024:.0f} KB), "
              f"{allocations['outstanding']} outstanding at the end ({allocations['outstandingBytes'] / 1024:.0f} KB)"
              + (f", {allocations['untracked']} more with no record" if allocations["untracked"] else ""))
        print("  outstanding allocations by call site (count, KB, frame range; callers):")
        for entry in allocations["bySite"][:8]:
            print(f"    {entry['count']}, {entry['bytes'] / 1024:.0f} KB, frames {entry['firstFrame']} to {entry['lastFrame']}: {entry['site']}")
            print(f"      {' <- '.join(entry['stack'][:6])}")
    churn = allocations.get("churn")
    if churn:
        print(f"allocation churn: {churn['allocations']} allocations and {churn['frees']} frees a capture, "
              f"{churn['perFrame']['allocations']:.1f} allocations, {churn['perFrame']['bytesAllocated'] / 1024:.1f} KB allocated, "
              f"{churn['perFrame']['bytesFreed'] / 1024:.1f} KB freed per frame")
        if churn["bySite"]:
            print("  by call site (allocations, KB allocated, frees, KB freed; callers):")
            for entry in churn["bySite"][:8]:
                print(f"    {entry['allocations']}, {entry['bytes'] / 1024:.0f} KB, {entry['frees']} frees, {entry['freedBytes'] / 1024:.0f} KB: "
                      f"{entry['site']}")
                print(f"      {' <- '.join(entry['stack'][:6])}")
    memory = report["memory"]
    if memory["freeMemoryLowest"] is not None:
        parts = [("min free memory", "freeMemoryLowest"), ("peak heap", "heapUsedHighest"), ("peak GPU heap", "gpuHeapUsedHighest"),
                 ("peak staging per frame", "stagingBytesAFrameHighest"), ("peak push buffer per frame", "pushBufferBytesAFrameHighest")]
        print("memory: " + ", ".join(f"{label} {memory[key] / 1024:.0f} KB" for label, key in parts if memory[key] is not None))
    memory_map = report.get("memoryMap")
    if memory_map:
        print("memory map at %.2f s: %s" % (memory_map["at"] / 1000, ", ".join(
            f"{block['name']} {block['bytes'] / 1024:.0f} KB" for block in memory_map["blocks"])))
        details = memory_map
        print(f"  details: title image {details['titleImageBytes'] / 1024:.0f} KB, heap {details['heapUsedBytes'] / 1024:.0f} KB used / "
              f"{details['heapFreeBytes'] / 1024:.0f} KB free (largest free {details['heapLargestFreeBytes'] / 1024:.0f} KB), "
              f"GPU heap {details['gpuHeapUsedBytes'] / 1024:.0f} of {details['gpuHeapReservedBytes'] / 1024:.0f} KB used "
              f"(largest free {details['gpuHeapLargestFreeBytes'] / 1024:.0f} KB), profiler {details['profilerBytes'] / 1024:.0f} KB, "
              f"kernel and extensions {details['kernelAndExtensionsBytes'] / 1024:.0f} KB")
        if details["change"]:
            change = details["change"]
            print("  change: " + ", ".join(f"{name} {delta / 1024:+.0f} KB" for name, delta in change["details"].items() if delta))
    snapshot_diff = report.get("snapshotDiff")
    if snapshot_diff:
        resources = snapshot_diff["resources"]
        print(f"snapshots {snapshot_diff['fromAt'] / 1000:.2f} s to {snapshot_diff['toAt'] / 1000:.2f} s: "
              f"{len(resources['added'])} resources added ({resources['addedBytes'] / 1024:.0f} KB), "
              f"{len(resources['removed'])} removed ({resources['removedBytes'] / 1024:.0f} KB), "
              f"{len(resources['grown'])} grown (+{resources['grownBytes'] / 1024:.0f} KB)")
        for label, key, amount in (("added", "added", "bytes"), ("removed", "removed", "bytes"), ("grown", "grown", "deltaBytes")):
            for entry in resources[key][:5]:
                print(f"  {label}: {entry['kind']}{' ' + str(entry['name']) if entry['name'] else ''} {entry[amount] / 1024:.0f} KB")
    resources = report["resources"]
    if resources["count"]:
        print(f"resources at {resources['at'] / 1000:.2f} s: {resources['count']}, {resources['bytes'] / 1024:.0f} KB")
        for kind, entry in resources["byKind"].items():
            print(f"  {kind}: {entry['count']}, {entry['bytes'] / 1024:.0f} KB")
        print("  largest:")
        for resource in resources["largest"][:10]:
            shape = f" {resource.get('width', 0)}x{resource.get('height', 0)}" if resource.get("width") else ""
            named = f" {resource['name']}" if resource["name"] else ""
            print(f"    {resource['kind']}{named}: {resource['bytes'] / 1024:.0f} KB{shape} {resource.get('format', '')}".rstrip()
                  + (f", {resource['levels']} levels" if resource["kind"] == "texture" else "")
                  + (f", created at {resource['madeAt']}" if resource.get("madeAt") else ""))
    pictures = report["pictures"]
    if pictures["count"]:
        print(f"frame replay: {pictures['count']} draws captured (`xodk profile pictures` exports them)")
    frame = report["capturedFrame"]
    unmeasured = frame.get("unmeasured") or {}
    unmeasured_total = sum(unmeasured.values())
    if unmeasured_total:
        causes = ", ".join(f"{name} {count}" for name, count in unmeasured.items() if count)
        total_draws = frame.get("totalDraws", frame["draws"] + unmeasured_total)
        print(f"captured frame unmeasured: {unmeasured_total} of {total_draws} draws ({causes})")
    if frame["draws"]:
        print(f"captured frame: {frame['draws']} draws, {frame['gpuMilliseconds']:.2f} ms GPU, {frame['pixels']} pixels written"
              + (f", overdraw {frame['overdraw']:.2f}x" if frame["screenPixels"] else ""))
        for name, entry in frame["bySpan"].items():
            print(f"  span {name}: {entry['draws']} draws, {entry['gpuMilliseconds']:.2f} ms, {entry['pixels']} pixels")
        print("  most expensive draws (GPU ms, pixels, CPU µs, span, call site):")
        for entry in frame["costliest"][:10]:
            print(f"    draw {entry['draw']}: {entry['gpuMilliseconds']:.3f} ms, {entry['pixels']} pixels, {entry['cpuMicroseconds']:.1f} µs, {entry['span']}, "
                  f"{entry['site']}" + (" [GPU time includes unmeasured draws before it]" if entry.get("includesUnmeasured") else ""))
        print("  GPU time by call site:")
        for entry in frame["bySite"][:8]:
            print(f"    {entry['gpuMilliseconds']:6.2f} ms, {entry['draws']} draws, {entry['pixels']} pixels: {entry['site']}")
    if nv2a:
        # A set-up whose draws wrote no pixel in the measured frame cost no fill, so the text report leaves it out.
        setups = [row for row in nv2a.get("combinerSetups", []) if row.get("pixels")]
        if setups:
            print("combiner set-ups (setup, stages, dead/copy-only, textures read/enabled, draws, GPU ms, pixels, where):")
            for row in setups[:12]:
                print(f"    set-up {row['setup']}: {row.get('stages', '?')} stages, dead {row.get('deadStages', [])}, copy-only "
                      f"{row.get('copyOnlyStages', [])}, textures read {row.get('readsTextureUnits', [])}, enabled "
                      f"{row.get('enabledTextureUnits', [])}, {row['draws']} draws, {row['gpuMilliseconds']:.2f} ms GPU, "
                      f"{row['pixels']} pixels, {row.get('where', '')}")
        program_rows = nv2a.get("programs", [])
        if program_rows:
            print("vertex programs (serial, slots, kind, draws, vertices, slots x vertices a frame, GPU ms, pixels, where):")
            for row in program_rows[:12]:
                load = row.get("vertexLoadPerFrame")
                print(f"    program {row['serial']}: {row.get('slots')} slots, {row.get('kind')}, {row['draws']} draws, "
                      f"{row['vertices']} vertices, " + (f"{load:.0f} slots x vertices/frame, " if load is not None else "unknown slots, ")
                      + f"{row['gpuMilliseconds']:.2f} ms GPU, {row['pixels']} pixels, {row.get('where', '')}")
        sampling = nv2a.get("sampling") or {}
        if sampling.get("draws") and sampling.get("byFilter"):
            print("texture sampling (minify, anisotropy, draws, GPU ms, pixels):")
            for row in sampling["byFilter"][:12]:
                print(f"    {row['minify']}, {row['anisotropy']}x: {row['draws']} draws, {row['gpuMilliseconds']:.2f} ms GPU, {row['pixels']} pixels")
        pipeline = nv2a.get("drawPipeline") or {}
        if pipeline.get("byStageCount"):
            print("GPU time by combiner stage count (captured frame):")
            for row in pipeline["byStageCount"]:
                print(f"    {row['stages']} stages: {row['draws']} draws, {row['gpuMilliseconds']:.2f} ms GPU, {row['pixels']} pixels")
        target_rows = nv2a.get("targets") or []
        if target_rows:
            print("render targets (target, size, samples, colour/depth, depth buffer, draws, GPU ms, pixels, depth culling, reasons):")
            for row in target_rows[:12]:
                depth = f"{row['depthFormat']}/{row['depthSource']}"
                if row.get("hasDepth"):
                    tile = f"tile {row['depthTile']}" if row.get("depthTiled") else "untiled"
                    if row.get("depthCompressed"):
                        tile += f", tags from {row['depthFirstTag']}"
                    depth += f", {tile}"
                    if row.get("swizzled"):
                        depth += ", swizzled"
                    if row.get("depthTiled") and not row.get("depthCompressed"):
                        depth += ", uncompressed"
                reasons = ", ".join(row.get("depthCullingReasons") or [])
                print(f"    target {row['target']}: {row['width']}x{row['height']} x{row['samples']} {row['colorFormat']}/{depth}, "
                      f"{row['draws']} draws, {row['gpuMilliseconds']:.2f} ms GPU, {row['pixels']} pixels, "
                      f"depth culling {'on' if row.get('depthCulling') else 'off'}"
                      + (f" ({reasons})" if reasons else ""))
        if pipeline.get("byVertexBytes"):
            print("draws by bytes per vertex: " + ", ".join(f"{key} B {value}" for key, value in sorted(
                pipeline["byVertexBytes"].items(), key=lambda item: int(item[0]))))


def wait_for_title_frame(host, port, name, timeout):
    """Waits until the debugger names a title whose path or name holds name (any case) as running and the frame on screen
    has a pixel that is not black: the title is up and drawing. Fails after timeout seconds. Each look is one stop of the
    console, a few seconds apart: back-to-back stops starve a title (or the dashboard starting it)."""
    deadline = time.monotonic() + timeout
    seen, last = "", "nothing read yet"
    while time.monotonic() < deadline:
        try:
            # Whether the title runs, asked without stopping the console; only then one stop to read its frame.
            facts = quiet_status(host, port)
            if facts is not None:
                seen = facts.get("title", "") or seen
                if name.lower() not in seen.lower() and name.lower() not in facts.get("title_name", "").lower():
                    last = f"{name} is not running yet"
                    time.sleep(1)
                    continue
            text, accepted, pixels, seconds = read_screen(host, port, name)
            seen = parse_status_line(text).get("title", "") if text.startswith("oxos_gdb") else seen
            if pixels and any(pixels):
                say(f"{name} runs and draws ({time.monotonic() - deadline + timeout:.1f} s)")
                return text, accepted, pixels, seconds
            last = "the screen was black" if pixels else ("the display was off" if accepted else f"{name} is not running yet")
        except (OSError, ConnectionError, ValueError) as error:
            last = str(error) or type(error).__name__
        time.sleep(3)
    fail(f"{name} did not run and draw within {timeout:.0f} s (running: {seen or 'unknown'}; last look: {last})")


def screenshot(arguments):
    arguments.debugger, arguments.out = (None, arguments.places[0]) if len(arguments.places) == 1 else arguments.places[:2]
    if not arguments.debugger and not arguments.pixels:
        arguments.debugger = console_setting("XODK_CONSOLE")
    if arguments.pixels:
        display = parse_display(arguments.display or "")
        if display is None:
            fail(no_frame_reason(arguments.display or ""))
        facts = save_screenshot(arguments.out, pathlib.Path(arguments.pixels).read_bytes(), display, arguments.display, arguments.aspect)
        say(f"{arguments.out}: {describe_shape(facts)}")
        print(json.dumps(facts))
        return
    if not arguments.debugger:
        fail("screenshot needs the debugger, HOST[:PORT]")
    host, port = host_and_port(arguments.debugger, DEBUGGER_PORT)
    if arguments.wait_for_title:
        # The frame that showed the title drawing is the screenshot.
        text, accepted, pixels, seconds = wait_for_title_frame(host, port, arguments.wait_for_title, arguments.timeout)
    else:
        # Further tries a few seconds apart: right after another connection (a `monitor` a moment before, a title starting)
        # the debugger, or xemu's port forward, sometimes does not answer the first one.
        for attempt in range(3):
            try:
                text, accepted, pixels, seconds = read_screen(host, port)
                break
            except (OSError, ConnectionError, ValueError) as error:
                if attempt == 2:
                    fail(f"{debugger_name(host, port)}: {error or 'timed out'}")
                time.sleep(3)
    if not accepted or "framebuffer" not in text:
        fail(f"{debugger_name(host, port)} has no `monitor display` (screenshots need OXOS 0.6.8 or later, with its oxos_gdb 1.2.0)")
    display = parse_display(text)
    if display is None:
        fail(no_frame_reason(text))
    facts = save_screenshot(arguments.out, pixels, display, text, arguments.aspect)
    say(f"{arguments.out}: {describe_shape(facts)}, read in {seconds:.1f} s")
    print(json.dumps(facts))


# --- The serial bridge

class SerialSplitter:
    """Splits what the console's serial port sends into gdb's part (remote protocol packets and their acks) and the
    console's log lines. A packet is `$...#xx` with a correct checksum and no line break; an ack (`+`, `-`) only answers
    a packet of gdb's (sent_packet); anything else is log text. `O` packets (output while the target runs) go to gdb and
    are logged too."""

    LONGEST_PACKET = 65536

    def __init__(self):
        self.text = bytearray()
        self.packet = None
        self.checksum_left = 0
        self.acks_due = 0

    def sent_packet(self, data):
        """gdb sent data to the console: each packet in it gets an ack."""
        self.acks_due += data.count(b"$")

    def feed(self, data):
        """[("gdb", bytes) | ("log", str)] for data, in order."""
        out = []
        for byte in data:
            if self.packet is not None:
                self.packet.append(byte)
                if self.checksum_left:
                    self.checksum_left -= 1
                    if self.checksum_left == 0:
                        self.finish_packet(out)
                elif byte == ord("#"):
                    self.checksum_left = 2
                elif byte == ord("\n"):
                    self.text.extend(self.packet[:-1])
                    self.packet = None
                    self.end_line(out)
                elif len(self.packet) > self.LONGEST_PACKET:
                    self.text.extend(self.packet)
                    self.packet = None
                continue
            if byte == ord("$"):
                self.packet = bytearray(b"$")
            elif byte in b"+-" and self.acks_due:
                self.acks_due -= 1
                out.append(("gdb", bytes([byte])))
            elif byte == ord("\n"):
                self.end_line(out)
            elif byte != ord("\r"):
                self.text.append(byte)
        return out

    def finish_packet(self, out):
        packet, self.packet = bytes(self.packet), None
        body, checksum = packet[1:-3], packet[-2:]
        try:
            valid = sum(body) & 0xFF == int(checksum, 16)
        except ValueError:
            valid = False
        if not valid:
            self.text.extend(packet)
            return
        out.append(("gdb", packet))
        self.acks_due = 0  # an answer: gdb's packet arrived (no-ack mode sends no acks at all)
        if body.startswith(b"O") and body != b"OK":
            try:
                for line in bytes.fromhex(body[1:].decode()).decode(errors="replace").splitlines():
                    out.append(("log", line))
            except ValueError:
                pass

    def end_line(self, out):
        out.append(("log", self.text.decode(errors="replace")))
        self.text.clear()


SERIAL_BAUD_RATES = (9600, 19200, 38400, 57600, 115200)
BAUD_RATES = {rate: getattr(termios, f"B{rate}") for rate in SERIAL_BAUD_RATES} if termios else {}


def port_users(device):
    """The other processes that have the serial device open: [(pid, command line)], from /proc (Linux; elsewhere none
    are found). A second reader of a serial port gets only part of what arrives."""
    try:
        real = os.path.realpath(device)
        processes = [entry for entry in os.listdir("/proc") if entry.isdigit() and int(entry) != os.getpid()]
    except OSError:
        return []
    users = []
    for pid in processes:
        try:
            if any(os.readlink(f"/proc/{pid}/fd/{fd}") == real for fd in os.listdir(f"/proc/{pid}/fd")):
                with open(f"/proc/{pid}/cmdline", "rb") as command:
                    users.append((int(pid), command.read().replace(b"\0", b" ").decode(errors="replace").strip()))
        except OSError:
            continue  # gone, or another user's
    return users


class PosixSerialPort:
    """A serial device open for the bridge: select waits on it, read gives what has arrived, write sends all of data."""

    def __init__(self, descriptor, device):
        self.descriptor = descriptor
        self.device = device

    def fileno(self):
        return self.descriptor

    def read(self):
        try:
            return os.read(self.descriptor, 4096)
        except BlockingIOError:
            return b""  # ready, then nothing to read (another reader of the port took it): not an error

    def write(self, data):
        write_all(self.descriptor, data)


class WindowsSerialPort:
    """A COM port open for the bridge, through Win32's serial calls (SetCommState and SetCommTimeouts, in Microsoft's
    "Communications Resources"): raw at baud, 8N1, without flow control, DTR and RTS on as a POSIX open leaves them,
    and not shared (Windows opens a COM port for one program at a time). select waits on sockets only there, so a
    thread passes what the port receives through a socket pair. A read of the port returns as soon as bytes are there,
    or empty after 20 ms: the port's handle takes one call at a time, and a write waits no longer than that."""

    GENERIC_READ_WRITE = 0xC0000000
    OPEN_EXISTING = 3
    INVALID_HANDLE = ctypes.c_void_p(-1).value
    PURGE_RX_AND_TX_CLEAR = 0x000C
    MAXDWORD = 0xFFFFFFFF

    class DCB(ctypes.Structure):
        _fields_ = [("DCBlength", ctypes.c_uint32), ("BaudRate", ctypes.c_uint32), ("flags", ctypes.c_uint32), ("wReserved", ctypes.c_uint16),
                    ("XonLim", ctypes.c_uint16), ("XoffLim", ctypes.c_uint16), ("ByteSize", ctypes.c_uint8), ("Parity", ctypes.c_uint8),
                    ("StopBits", ctypes.c_uint8), ("XonChar", ctypes.c_char), ("XoffChar", ctypes.c_char), ("ErrorChar", ctypes.c_char),
                    ("EofChar", ctypes.c_char), ("EvtChar", ctypes.c_char), ("wReserved1", ctypes.c_uint16)]

    # fBinary, fDtrControl = DTR_CONTROL_ENABLE, fRtsControl = RTS_CONTROL_ENABLE; no flow control, no character replaced.
    DCB_FLAGS = 0x0001 | 0x0010 | 0x1000

    def __init__(self, device, baud):
        self.device = device
        self.kernel32 = kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel32.CreateFileW.restype = ctypes.c_void_p
        kernel32.CreateFileW.argtypes = (ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p)
        for call in (kernel32.GetCommState, kernel32.SetCommState, kernel32.SetCommTimeouts):
            call.argtypes = (ctypes.c_void_p, ctypes.c_void_p)
        kernel32.PurgeComm.argtypes = (ctypes.c_void_p, ctypes.c_uint32)
        for call in (kernel32.ReadFile, kernel32.WriteFile):
            call.argtypes = (ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p)
        kernel32.CloseHandle.argtypes = (ctypes.c_void_p,)
        # COM10 and above are opened by their device path only; it names the lower ports too.
        path = device if device.startswith("\\\\") else "\\\\.\\" + device
        self.handle = kernel32.CreateFileW(path, self.GENERIC_READ_WRITE, 0, None, self.OPEN_EXISTING, 0, None)
        if self.handle in (None, self.INVALID_HANDLE):
            error = ctypes.get_last_error()
            if error == 5:  # ERROR_ACCESS_DENIED: Windows's answer for a port a program has open
                fail(f"{device} is in use by another program (a terminal program, or another serial bridge); close it first")
            fail(f"{device}: {ctypes.FormatError(error)}")
        state = self.DCB()
        state.DCBlength = ctypes.sizeof(state)
        if not kernel32.GetCommState(self.handle, ctypes.byref(state)):
            fail(f"{device} is not a serial port ({ctypes.FormatError(ctypes.get_last_error())})")
        state.BaudRate, state.flags, state.ByteSize, state.Parity, state.StopBits = baud, self.DCB_FLAGS, 8, 0, 0
        timeouts = (ctypes.c_uint32 * 5)(self.MAXDWORD, self.MAXDWORD, 20, 0, 0)
        if not kernel32.SetCommState(self.handle, ctypes.byref(state)) or not kernel32.SetCommTimeouts(self.handle, ctypes.byref(timeouts)):
            fail(f"{device} did not take {baud} baud, 8N1 ({ctypes.FormatError(ctypes.get_last_error())})")
        kernel32.PurgeComm(self.handle, self.PURGE_RX_AND_TX_CLEAR)
        self.received, self.feed = socket.socketpair()
        self.error = None
        threading.Thread(target=self.pass_on, daemon=True).start()

    def pass_on(self):
        """The reader thread: what the port receives goes into the socket pair; a failed read (an adapter pulled out)
        ends it, and the pair's closing tells the bridge."""
        buffer = ctypes.create_string_buffer(4096)
        count = ctypes.c_uint32()
        while self.kernel32.ReadFile(self.handle, buffer, len(buffer), ctypes.byref(count), None):
            if count.value:
                self.feed.sendall(buffer.raw[:count.value])
        self.error = ctypes.FormatError(ctypes.get_last_error())
        self.feed.close()

    def fileno(self):
        return self.received.fileno()

    def read(self):
        data = self.received.recv(4096)
        if not data:
            raise OSError(0, self.error or "the port closed")
        return data

    def write(self, data):
        count = ctypes.c_uint32()
        while data:
            if not self.kernel32.WriteFile(self.handle, data, len(data), ctypes.byref(count), None):
                raise OSError(0, ctypes.FormatError(ctypes.get_last_error()))
            data = data[count.value:]


def open_serial(device, baud):
    """The device opened raw at baud, 8N1, without flow control or modem lines, and held exclusively (TIOCEXCL: nothing
    else opens it while the bridge runs; on Windows a COM port is). A port another process holds is refused, naming it
    where the system tells which."""
    if WINDOWS:
        return WindowsSerialPort(device, baud)
    users = port_users(device)
    if users:
        pid, command = users[0]
        fail(f"{device} is in use by process {pid} ({command[:120]}); stop it first")
    try:
        port = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    except PermissionError:
        fail(f"{device}: permission denied (on Linux, add yourself to the dialout group and log in again)")
    except OSError as error:
        fail(f"{device}: {error.strerror}")
    attributes = termios.tcgetattr(port)
    attributes[0] = 0                                                    # iflag: raw input
    attributes[1] = 0                                                    # oflag: raw output
    attributes[2] = termios.CS8 | termios.CREAD | termios.CLOCAL       # cflag: 8N1, no modem lines
    attributes[3] = 0                                                    # lflag: no echo, no line editing
    attributes[4] = attributes[5] = BAUD_RATES[baud]
    attributes[6][termios.VMIN] = 0
    attributes[6][termios.VTIME] = 0
    termios.tcsetattr(port, termios.TCSANOW, attributes)
    termios.tcflush(port, termios.TCIOFLUSH)
    try:
        fcntl.ioctl(port, termios.TIOCEXCL)
    except (OSError, AttributeError):
        pass  # not every system has exclusive mode
    return PosixSerialPort(port, device)


def ask_status(port):
    """Once, as the bridge starts: what runs, from the debugger's `monitor info` through the bridge itself. Asking pauses the
    title for a moment (the debugger stops for any packet); the detach resumes it. Prints "status: LINE" with the
    debugger's status line (the same text as its network discovery answer), or "status: unknown"."""
    line = "unknown"
    # Twice at most: a packet the serial line damaged gets no answer (the debugger NAKs or drops it); the short `?` first
    # (the break-in) fits the UART's 16-byte FIFO, `monitor info` follows once the debugger reads the line.
    for _ in range(2):
        try:
            debugger = RemoteDebugger("127.0.0.1", port, timeout=3)
            try:
                debugger.stop()
                text, _ = debugger.monitor("info")
                debugger.detach()  # resumes the title (and leaves the debugger not attached)
            finally:
                debugger.close()
            line = next((each for each in text.splitlines() if each.startswith("oxos_gdb ")), line)
            break
        except (OSError, ConnectionError, ValueError):
            continue
    say(f"status: {line}")


# While the bridge runs, a NUL every few seconds, so the console's debugger knows a PC is on its serial port (oxos_gdb's
# SERIAL_HOST bit: a byte in the last 10 seconds). The debugger drops a NUL between packets; inside one it would break
# the packet, so it goes only between gdb's packets, and not while a booting console's debugger does not read yet.
# Never 0xFD or 'P': a Modxo chip takes 0xFD 'P' anywhere in the stream as a press of the power button.
KEEPALIVE = b"\x00"
KEEPALIVE_SECONDS = 3


class PacketTracker:
    """Follows gdb's bytes to the console: whether they stopped between packets (not inside `$...#xx`)."""

    def __init__(self):
        self.inside = False
        self.checksum_left = 0

    def feed(self, data):
        for byte in data:
            if not self.inside:
                self.inside = byte == ord("$")
            elif self.checksum_left:
                self.checksum_left -= 1
                self.inside = self.checksum_left > 0
            elif byte == ord("#"):
                self.checksum_left = 2

    def between_packets(self):
        return not self.inside


# The kernel's first line at each boot, and its debugger's line once it reads the serial port.
KERNEL_BANNER = "OXOS kernel ("
DEBUGGER_READY = "gdb: stub ready"
# How long gdb's bytes wait for that line after a boot at most.
READY_WAIT_SECONDS = 15


def write_all(port, data):
    while data:
        try:
            written = os.write(port, data)
        except BlockingIOError:
            select.select([], [port], [], 1.0)
            continue
        data = data[written:]


def serial_bridge(arguments):
    port = open_serial(arguments.device, arguments.baud)
    server = socket.create_server(("127.0.0.1", arguments.port))
    say(f"serial bridge for {arguments.device} on 127.0.0.1:{server.getsockname()[1]}")
    if arguments.status:
        threading.Thread(target=ask_status, args=(server.getsockname()[1],), daemon=True).start()
    signal.signal(signal.SIGTERM, lambda *_: sys.exit(0))
    splitter = SerialSplitter()
    tracker = PacketTracker()
    last_written = time.monotonic()

    def write_to_console(data):
        nonlocal last_written
        tracker.feed(data)
        port.write(data)
        last_written = time.monotonic()

    client = None
    # gdb's bytes wait while the console boots: from the kernel's banner until its debugger says it reads the port again
    # (a packet sent into a boot is lost, and gdb would wait out its timeout).
    debugger_ready = True
    held = b""
    boot_seen = 0.0
    while True:
        # A ready line lost on the way must not hold gdb for ever.
        if not debugger_ready and time.monotonic() - boot_seen > READY_WAIT_SECONDS:
            debugger_ready = True
            if client and held:
                write_to_console(held)
            held = b""
        if debugger_ready and not held and tracker.between_packets() and time.monotonic() - last_written >= KEEPALIVE_SECONDS:
            write_to_console(KEEPALIVE)
        readable, _, _ = select.select([port, server] + ([client] if client else []), [], [], 1.0)
        if server in readable:
            connection, _ = server.accept()
            if client:
                client.close()  # one gdb at a time: the newest
            client = connection
            client.settimeout(10)
        if port in readable:
            try:
                data = port.read()
            except OSError as error:
                fail(f"{arguments.device}: {error.strerror}")
            for kind, payload in splitter.feed(data):
                if kind == "log":
                    print(f"console: {payload}", flush=True)
                    if payload.startswith(KERNEL_BANNER):
                        debugger_ready = False
                        boot_seen = time.monotonic()
                    elif DEBUGGER_READY in payload and not debugger_ready:
                        debugger_ready = True
                        if client and held:
                            write_to_console(held)
                        held = b""
                elif client:
                    try:
                        client.sendall(payload)
                    except OSError:
                        client.close()
                        client = None
        if client and client in readable:
            try:
                data = client.recv(4096)
            except OSError:
                data = b""
            if not data:
                client.close()
                client = None
                held = b""
                continue
            splitter.sent_packet(data)
            if debugger_ready:
                write_to_console(data)
            else:
                held += data


# --- xemu

def xemu_files(folder):
    folder = pathlib.Path(folder).expanduser().resolve()
    run = folder / "run"
    return folder, run, run / "xemu.pid"


def listening(port):
    """Whether something listens on TCP 127.0.0.1:port, from /proc (connecting to xemu's paused GDB server would let it
    run on when the probe disconnects); elsewhere, after a fixed wait."""
    tables = [pathlib.Path("/proc/net/tcp")]
    if not tables[0].exists():
        time.sleep(3)
        return True
    for line in tables[0].read_text().splitlines()[1:]:
        fields = line.split()
        local, state = fields[1], fields[3]
        if local.endswith(f":{port:04X}") and state == "0A":
            return True
    return False


QMP_SOCKET = "qmp.sock"
QMP_PORT = "qmp.port"


def qmp_endpoint(run, new=False):
    """Where the QMP server of an xemu folder listens, as (xemu's -qmp argument, the address to connect to): the unix
    socket run/qmp.sock, or on Windows, where Python has no unix sockets, a TCP port of 127.0.0.1 kept in run/qmp.port
    (new: chosen now, for an xemu about to start). The address is None when the folder has none."""
    if not WINDOWS:
        path = run / QMP_SOCKET
        if new:
            path.unlink(missing_ok=True)
        return f"unix:{path},server,nowait", str(path)
    if new:
        (run / QMP_PORT).write_text(str(free_port()))
    try:
        port = int((run / QMP_PORT).read_text())
    except (OSError, ValueError):
        return None, None
    return f"tcp:127.0.0.1:{port},server,nowait", ("127.0.0.1", port)


def qmp_execute(address, requests, timeout=30):
    """Connects to xemu's QMP server at address (a unix socket's path, or (host, port)), waiting up to timeout for it to
    listen, and runs requests, each (command, arguments or None); returns their answers."""
    deadline = time.monotonic() + timeout
    while isinstance(address, str) and not os.path.exists(address):
        if time.monotonic() > deadline:
            raise TimeoutError("xemu's QMP socket did not appear")
        time.sleep(0.2)
    while True:
        connection = socket.socket(socket.AF_UNIX if isinstance(address, str) else socket.AF_INET)
        connection.settimeout(timeout)
        try:
            connection.connect(address)
            break
        except OSError:
            connection.close()
            if time.monotonic() > deadline:
                raise
            time.sleep(0.2)
    with connection:
        stream = connection.makefile("rw")
        stream.readline()

        def execute(name, arguments=None):
            stream.write(json.dumps({"execute": name, **({"arguments": arguments} if arguments else {})}) + "\n")
            stream.flush()
            while True:
                answer = json.loads(stream.readline())
                if "return" in answer or "error" in answer:
                    return answer

        execute("qmp_capabilities")
        return [execute(name, arguments) for name, arguments in requests]


def qmp_commands(address, commands, timeout=30):
    """Runs human-monitor commands through xemu's QMP server; returns their answers."""
    requests = [("human-monitor-command", {"command-line": command}) for command in commands]
    return [answer.get("return", "") for answer in qmp_execute(address, requests, timeout)]


def running_pid(pid_file):
    """The PID in pid_file when it is a running xemu (or an xemu folder's pad server), else None."""
    try:
        pid = int(pid_file.read_text())
    except (OSError, ValueError):
        return None
    return pid if process_is(pid, "xemu") else None


def launcher_discovered(port, seconds):
    """Whether the dashboard answers a discovery question through the PC's UDP port forwarded to it within seconds. Asked
    over UDP: TCP connections to xemu's port forward made before the dashboard's FTP server listens are taken by the
    forward and handed on later, where they hold the server's few client slots until they time out."""
    deadline = time.monotonic() + seconds
    with udp_socket() as probe:
        probe.settimeout(1)
        while time.monotonic() < deadline:
            for question in DISCOVERY_QUESTIONS:
                probe.sendto(question, ("127.0.0.1", port))
            try:
                probe.recvfrom(1024)
                return True
            except (socket.timeout, OSError):
                time.sleep(0.5)
    return False


def xemu_stop(arguments):
    _, run, pid_file = xemu_files(arguments.folder)
    stop_pad_server(run)
    pid = running_pid(pid_file)
    if pid is None:
        say("no xemu of this folder runs")
        pid_file.unlink(missing_ok=True)
        (run / "status.json").unlink(missing_ok=True)
        (run / QMP_PORT).unlink(missing_ok=True)
        return
    if WINDOWS:
        xemu_quit(run, lambda: running_pid(pid_file) is not None)
    if running_pid(pid_file) is not None:
        stop_process(pid, lambda: running_pid(pid_file) is not None)
    pid_file.unlink(missing_ok=True)
    (run / "status.json").unlink(missing_ok=True)
    (run / QMP_PORT).unlink(missing_ok=True)
    say(f"xemu stopped (pid {pid})")


def xemu_quit(run, runs, seconds=10):
    """Asks the xemu of a folder to quit through QMP and waits up to seconds for it. Windows's way to stop a process
    ends it where it stands, and what the emulated disk's image had not yet been given would be lost; quit closes the
    image first, as SIGTERM does on the other systems."""
    address = qmp_endpoint(run)[1]
    if address is None:
        return
    try:
        qmp_execute(address, [("quit", None)], timeout=5)
    except (OSError, ValueError):
        pass  # no answer (xemu at a stop of its own, or gone as it answered): the caller ends what still runs
    deadline = time.monotonic() + seconds
    while runs() and time.monotonic() < deadline:
        time.sleep(0.1)


def free_port(kind=socket.SOCK_STREAM):
    """A port on this PC nothing uses now (TCP or UDP), for a forward asked for as port 0."""
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def choose_ports(arguments):
    """Port 0 asks for a free one: each forward's port is chosen here, before xemu starts."""
    for name, kind in (("ftp_port", socket.SOCK_STREAM), ("gdb_port", socket.SOCK_STREAM), ("http_port", socket.SOCK_STREAM),
                       ("launcher_discovery_port", socket.SOCK_DGRAM), ("debugger_discovery_port", socket.SOCK_DGRAM)):
        if getattr(arguments, name, None) == 0:
            setattr(arguments, name, free_port(kind))
    if getattr(arguments, "emulator_gdb", None) == 0:
        arguments.emulator_gdb = free_port()


# Where xemu's own installs put it, when it is not on the PATH: the macOS app (xemu.app's download, or Homebrew's
# cask), ~/.local/bin and ~/Applications, where its Linux AppImage is often kept, and on Windows the folder
# `xodk xemu install` unpacks its release into.
XEMU_WINDOWS_PROGRAM = "~/.xodk/programs/xemu/xemu.exe"
XEMU_PLACES = ("/Applications/xemu.app/Contents/MacOS/xemu", "~/Applications/xemu.app/Contents/MacOS/xemu", "~/.local/bin/xemu",
               "~/Applications/xemu.AppImage", "~/.local/bin/xemu.AppImage") + ((XEMU_WINDOWS_PROGRAM,) if WINDOWS else ())
XEMU_MISSING = "xemu is not installed"


def find_xemu(choice):
    """The xemu to run: choice (--xemu, XODK_XEMU, VS Code's xodk.xemuPath) when it names a program, else xemu on the
    PATH or in one of XEMU_PLACES; stops with how to install it when there is none."""
    def is_path(text):
        return os.sep in text or "/" in text

    for candidate in [choice] + ([] if is_path(choice) else list(XEMU_PLACES)):
        path = pathlib.Path(candidate).expanduser()
        found = str(path) if is_path(candidate) and path.is_file() and os.access(path, os.X_OK) else shutil.which(candidate)
        if found:
            return found
    named = "" if choice == "xemu" else f" at {choice}"
    fail(f"{XEMU_MISSING}{named}. Run `xodk xemu install`, or install it from https://xemu.app (Linux: the AppImage, made "
         "executable and named xemu on the PATH, e.g. ~/.local/bin/xemu; macOS: brew install --cask xemu, or the app in "
         "/Applications; Windows: its zip unpacked anywhere), or name where it is: XODK_XEMU=PATH (make), --xemu PATH (xodk), "
         "the xodk.xemuPath setting (VS Code). Then run this again.")


XEMU_RELEASES = "https://api.github.com/repos/xemu-project/xemu/releases"


def xemu_install(arguments):
    """Installs xemu for this user from its release on GitHub, checked against the SHA-256 GitHub lists for the file: on
    Linux x86-64 the AppImage as ~/.local/bin/xemu, on Windows the zip unpacked into ~/.xodk/programs/xemu (--to names
    the program in both); on macOS through Homebrew; elsewhere it says where xemu comes from."""
    import hashlib
    import platform
    import urllib.request
    if sys.platform == "darwin":
        if not shutil.which("brew"):
            fail("install Homebrew (https://brew.sh), then run this again, or install xemu from https://xemu.app")
        subprocess.run(["brew", "install", "--cask", "xemu"], check=True, timeout=1800)
        return
    if WINDOWS:
        machine = "arm64" if platform.machine().lower() in ("arm64", "aarch64") else "x86_64"
        kind, pattern = f"Windows {machine} zip", rf"windows-{machine}\.zip$"
    elif sys.platform.startswith("linux") and os.uname().machine == "x86_64":
        kind, pattern = "x86_64 AppImage", r"x86_64\.AppImage$"
    else:
        fail("install xemu from https://xemu.app, then name it with XODK_XEMU (make) or --xemu (xodk)")
    url = f"{XEMU_RELEASES}/latest" if arguments.version == "latest" else f"{XEMU_RELEASES}/tags/{arguments.version}"
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "xodk"}), timeout=60) as answer:
        release = json.load(answer)
    assets = [asset for asset in release.get("assets", []) if re.search(pattern, asset["name"]) and "dbg" not in asset["name"]]
    if not assets:
        fail(f"xemu's release {release.get('tag_name')} has no {kind}")
    asset = assets[0]
    target = pathlib.Path(arguments.to or (XEMU_WINDOWS_PROGRAM if WINDOWS else "~/.local/bin/xemu")).expanduser()
    # On Windows the program's folder is the release's whole zip: it goes beside the folder until it is checked.
    part = target.parent.with_name(target.parent.name + ".zip.part") if WINDOWS else target.with_name(target.name + ".part")
    part.parent.mkdir(parents=True, exist_ok=True)
    say(f"downloading {asset['name']} ({release.get('tag_name')}, {asset['size'] / 1e6:.0f} MB)")
    digest = hashlib.sha256()
    with urllib.request.urlopen(urllib.request.Request(asset["browser_download_url"], headers={"User-Agent": "xodk"}), timeout=120) as answer, \
            open(part, "wb") as out:
        while chunk := answer.read(1 << 20):
            digest.update(chunk)
            out.write(chunk)
    expected = (asset.get("digest") or "").removeprefix("sha256:")
    if expected and expected != digest.hexdigest():
        part.unlink()
        fail(f"{asset['name']}: SHA-256 {digest.hexdigest()} is not the {expected} GitHub lists")
    if WINDOWS:
        unpack_xemu_zip(part, target)
        part.unlink()
    else:
        part.chmod(0o755)
        os.replace(part, target)
    say(f"installed xemu {release.get('tag_name')} as {target}" + ("" if WINDOWS or shutil.which("xemu") or str(target.parent) in os.environ.get("PATH", "")
                                                                   else f" (add {target.parent} to PATH, or set XODK_XEMU)"))


def unpack_xemu_zip(archive, target):
    """Unpacks xemu's Windows release (a zip with xemu.exe and what it loads, at its top or in one folder) so that the
    program is target, replacing the folder an earlier install made there. The new files are complete beside it
    before the old ones go; an xemu that still runs from the old folder holds it, and the install says so."""
    import zipfile
    folder = target.parent
    unpacked = folder.with_name(folder.name + ".new")
    shutil.rmtree(unpacked, ignore_errors=True)
    with zipfile.ZipFile(archive) as release:
        programs = [name for name in release.namelist() if name.rpartition("/")[2].lower() == "xemu.exe"]
        if not programs:
            fail(f"{archive.name} holds no xemu.exe")
        release.extractall(unpacked)
    inner = unpacked / pathlib.PurePosixPath(programs[0]).parent
    program = pathlib.PurePosixPath(programs[0]).name
    if program != target.name:
        os.replace(inner / program, inner / target.name)
    try:
        if folder.exists():
            shutil.rmtree(folder)
        os.replace(inner, folder)
    except OSError as error:
        fail(f"{folder} could not be replaced ({error}); stop the xemu that runs from it and run this again")
    shutil.rmtree(unpacked, ignore_errors=True)


def end_process_group(process):
    """Ends a process that leads a session of its own, and what it started: SIGTERM, then SIGKILL after 10 s. A group
    with no process left to signal is not an error: Linux answers ESRCH for it, and macOS EPERM once its processes have
    exited. On Windows, which has neither, the process and those it started are ended at once."""
    if WINDOWS:
        if process.poll() is None:
            stop_process(process.pid, lambda: process.poll() is None)
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            pass
        return
    for stop in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.killpg(process.pid, stop)
        except (ProcessLookupError, PermissionError):
            pass
        try:
            process.wait(10)
            return
        except subprocess.TimeoutExpired:
            pass


def xemu_environment(window, platform=sys.platform):
    """The environment an xemu starts in, and whether its window shows. Without a window xemu runs on SDL's offscreen
    driver (it still renders on the GPU; pixels through QMP's screendump). That driver has OpenGL on Linux only:
    elsewhere xemu would exit as it starts, so its window shows whether asked for or not."""
    environment = dict(os.environ)
    if not platform.startswith("linux"):
        return environment, True
    if not window:
        environment["SDL_VIDEODRIVER"] = "offscreen"
    elif environment.get("WAYLAND_DISPLAY") and not environment.get("SDL_VIDEODRIVER"):
        # As a native Wayland client xemu's window gets no title bar on GNOME, so it cannot be moved or resized; under
        # XWayland it is an ordinary window.
        environment["SDL_VIDEODRIVER"] = "x11"
    return environment, window


def make_eeprom(xemu, folder, seconds=30):
    """folder's eeprom.bin when there is none: xemu writes a new one when it starts without one (started paused, stopped
    once the file is there, within seconds), then its video flags get the HD modes, with the user section's checksum
    written again (the sum of its 32-bit words, the carries added back in, inverted; the checksum word counted as 0). A
    console's owner may turn modes off in it later: only a new EEPROM gets them."""
    eeprom = folder / "eeprom.bin"
    if eeprom.exists():
        return
    config = folder / "run" / "eeprom.toml"
    config.parent.mkdir(parents=True, exist_ok=True)
    config.write_text(f"[general]\nshow_welcome = false\n\n[sys.files]\nflashrom_path = '{folder / 'bios.bin'}'\neeprom_path = '{eeprom}'\n",
                      encoding="utf-8")
    # Without a window where xemu can run so; elsewhere (macOS) its window shows until the file is written.
    process = subprocess.Popen([xemu, "-config_path", str(config), "-S"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                               stderr=subprocess.DEVNULL, env=xemu_pad_environment(xemu_environment(False)[0], False), **detached())
    try:
        deadline = time.monotonic() + seconds
        while not (eeprom.exists() and eeprom.stat().st_size == 256):
            if time.monotonic() > deadline:
                fail(f"xemu did not write {eeprom}")
            time.sleep(0.1)
    finally:
        end_process_group(process)
        config.unlink(missing_ok=True)
    data = bytearray(eeprom.read_bytes())
    flags = struct.unpack_from("<I", data, EEPROM_VIDEO_FLAGS)[0] | VIDEO_480P | VIDEO_720P | VIDEO_1080I
    struct.pack_into("<I", data, EEPROM_VIDEO_FLAGS, flags)
    write_eeprom_checksum(data, EEPROM_USER_SECTION)
    eeprom.write_bytes(data)


def write_eeprom_checksum(data, section):
    """Writes a section's checksum into its first word: the sum of the section's 32-bit words, the carries added back
    in, inverted; the checksum word counted as 0."""
    start, end = section
    struct.pack_into("<I", data, start, 0)
    total = 0
    for offset in range(start, end, 4):
        total += struct.unpack_from("<I", data, offset)[0]
        total = (total & 0xFFFFFFFF) + (total >> 32)
    struct.pack_into("<I", data, start, ~total & 0xFFFFFFFF)


def give_card_even_mac_address(folder):
    """Clears bit 0 of the last byte of the card's MAC address in folder's eeprom.bin (xemu writes a random one); returns
    whether it changed. A title that shares the card with the debugger uses the card's address with that bit clear, and
    xemu's DHCP server hands out its addresses in turn, one for each MAC address that asks. The card's own address asks
    first at boot and gets 10.0.2.15, where the forwarded ports lead; with an odd address the launcher and the titles
    are another client and get 10.0.2.16, where nothing leads: no FTP, HTTP or discovery answer."""
    eeprom = folder / "eeprom.bin"
    data = bytearray(eeprom.read_bytes())
    last = EEPROM_MAC_ADDRESS + 5
    if len(data) != 256 or data[last] & 1 == 0:
        return False
    data[last] &= 0xFE
    write_eeprom_checksum(data, EEPROM_FACTORY_SECTION)
    eeprom.write_bytes(data)
    return True


def passive_ports(text):
    """--ftp-passive-ports as a range of ports (empty for none)."""
    if text in ("", "none"):
        return range(0)
    first, _, last = text.partition("-")
    try:
        ports = range(int(first), int(last or first) + 1)
    except ValueError:
        fail(f"--ftp-passive-ports {text} is not FIRST-LAST")
    if not ports or ports[0] < 1 or ports[-1] > 65535:
        fail(f"--ftp-passive-ports {text} is not a range of ports")
    return ports


def write_xemu_config(path, folder, iso, ftp_port, http_port, passive, pad_guid=None, no_pads=False):
    forwards = [f"{{host = {ftp_port}, guest = {FTP_PORT}, protocol = 'tcp'}}"] * bool(ftp_port) + \
        [f"{{host = {http_port}, guest = {HTTP_PORT}, protocol = 'tcp'}}"] * bool(http_port) + \
        [f"{{host = {port}, guest = {port}, protocol = 'tcp'}}" for port in passive]
    lines = [
        "[general]", "show_welcome = false", "skip_boot_anim = true", "",
        # A component (HDTV) cable, so the EEPROM's HD modes are offered (XODK Dash picks 720p).
        "[sys]", "avpack = 'hdtv'", "",
        "[sys.files]",
        f"flashrom_path = '{folder / 'bios.bin'}'",
        f"eeprom_path = '{folder / 'eeprom.bin'}'",
        f"hdd_path = '{folder / 'hdd.qcow2'}'",
        f"dvd_path = '{iso}'" if iso else "dvd_path = ''", "",
        "[net]", "enable = true", "backend = 'nat'",
        "[net.nat]",
        "forward_ports = [" + ", ".join(forwards) + "]", ""]
    # An xemu without a window and without the virtual pad binds no controller: none of the PC's pads reaches its
    # titles. One with a window and without the virtual pad gets no [input] table: xemu binds the real controllers it
    # finds, now or later, and its environment keeps the tool's virtual pads from it (xemu_pad_environment).
    pads = xemu_pad_binding(pad_guid) if pad_guid else (XEMU_NO_PADS if no_pads else "")
    # UTF-8, as xemu reads it, whatever this PC's own encoding (a Windows user folder with an accented name).
    path.write_text("\n".join(lines) + ("\n" + pads if pads else ""), encoding="utf-8")


def take_xemu_lock(path, seconds=1800):
    """Takes --lock's file for the xemu about to start, waiting up to seconds while another xemu has it; returns the
    open file. xemu inherits the file's lock and holds it while it runs. Windows passes no lock on to a program: there
    the file names the xemu that has it (its PID, written by the start under the file's lock), and is free once that
    xemu has stopped."""
    deadline = time.monotonic() + seconds
    while True:
        lock = open(path, "a+")
        if try_lock(lock):
            lock.seek(0)
            holder = lock.read().strip() if WINDOWS else ""
            if not (holder.isdigit() and process_is(int(holder), "xemu")):
                return lock
        lock.close()
        if time.monotonic() > deadline:
            fail(f"{path} stayed taken for {seconds // 60} minutes")
        time.sleep(1)


def xemu_start(arguments):
    arguments.xemu = find_xemu(arguments.xemu)
    folder, run, pid_file = xemu_files(arguments.folder)
    choose_ports(arguments)
    own_config = not (folder / "bios.bin").exists() or not (folder / "hdd.qcow2").exists()
    if own_config and arguments.emulator_gdb:
        say(f"{folder} is not set up: xemu runs with its own settings (its BIOS and disk)")
    elif own_config:
        fail(f"{folder} is not set up; run `xodk xemu setup {folder} ...` first (docs/debugging.md in the SDK)")
    if (folder / SETUP_UNFINISHED).exists() and not getattr(arguments, "setting_up", False):
        fail(f"`xodk xemu setup` did not finish for {folder}, so its disk's debugger is not turned on: run it again")
    run.mkdir(parents=True, exist_ok=True)
    # One start at a time per folder (a double click starts two at once): held until the new xemu's PID is written.
    starting = open(run / "start.lock", "a")
    deadline = time.monotonic() + 40 * 60  # longer than a start's own wait for --lock
    while not try_lock(starting):
        if time.monotonic() > deadline:
            fail(f"another start of {folder} did not finish in 40 minutes")
        time.sleep(0.2)
    if running_pid(pid_file) is not None:
        xemu_stop(arguments)
    iso = pathlib.Path(arguments.iso).resolve() if arguments.iso else folder / "launcher.iso"
    iso = iso if iso.exists() else None
    qmp_argument, qmp = qmp_endpoint(run, new=True)
    environment, window = xemu_environment(arguments.window)
    if window and not arguments.window:
        say("xemu runs with its window: without one it needs SDL's offscreen driver, which has OpenGL on Linux only")
    pad_guid = None
    if own_config:
        if getattr(arguments, "pad", None):
            say("no virtual pad: xemu runs with its own settings, which bind its controllers")
        command = [arguments.xemu] + (["-dvd_path", str(iso)] if iso else [])
    else:
        config = run / "xemu.toml"
        make_eeprom(arguments.xemu, folder)
        if give_card_even_mac_address(folder):
            say("the emulated card's MAC address was odd: made even, so the launcher and the titles get the address the ports are forwarded to")
        pad_guid = start_pad_server(folder, run) if wants_pad(arguments) else None
        write_xemu_config(config, folder, iso, None if arguments.emulator_gdb else arguments.ftp_port,
                          None if arguments.emulator_gdb else arguments.http_port,
                          range(0) if arguments.emulator_gdb else passive_ports(arguments.ftp_passive_ports), pad_guid,
                          no_pads=not window)
        # The console's serial port (the kernel's and the debugger's log) goes to run/serial.log.
        command = [arguments.xemu, "-config_path", str(config), "-qmp", qmp_argument,
                   "-device", "lpc47m157", "-serial", f"file:{run / 'serial.log'}"]
    environment = xemu_pad_environment(environment, pad_guid is not None)
    if arguments.emulator_gdb:
        command += ["-gdb", f"tcp:127.0.0.1:{arguments.emulator_gdb}", "-S"]
    command += arguments.xemu_argument
    lock = None
    if arguments.lock:
        say(f"waiting for {arguments.lock}")
        lock = take_xemu_lock(arguments.lock)
    process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=open(run / "xemu.log", "w"), stderr=subprocess.STDOUT,
                               pass_fds=[lock.fileno()] if lock and not WINDOWS else [], env=environment, **detached())
    pid_file.write_text(str(process.pid))
    if lock and WINDOWS:
        lock.truncate(0)
        lock.write(str(process.pid))
        lock.close()
    starting.close()
    try:
        if arguments.emulator_gdb:
            deadline = time.monotonic() + 60
            while not listening(arguments.emulator_gdb):
                if process.poll() is not None or time.monotonic() > deadline:
                    fail(f"xemu's GDB server did not start (see {run / 'xemu.log'})")
                time.sleep(0.2)
        else:
            forwards = [f"tcp::{arguments.gdb_port}-{XEMU_DEBUGGER_ADDRESS}:{DEBUGGER_PORT}",
                        f"udp::{arguments.launcher_discovery_port}-{XEMU_FIRST_DHCP_ADDRESS}:{DISCOVERY_PORT}",
                        f"udp::{arguments.debugger_discovery_port}-{XEMU_DEBUGGER_ADDRESS}:{DISCOVERY_PORT}"]
            try:
                answers = qmp_commands(qmp, [f"hostfwd_add {XEMU_NETWORK_DEVICE} {forward}" for forward in forwards])
            except (OSError, ValueError) as error:
                fail(f"xemu did not start: its QMP server does not answer ({error or 'timed out'}); see {run / 'xemu.log'}")
            for forward, answer in zip(forwards, answers):
                if answer.strip():
                    fail(f"xemu could not forward {forward}: {answer.strip()}")
    except BaseException:
        process.kill()
        pid_file.unlink(missing_ok=True)
        stop_pad_server(run)
        raise
    status = {"pid": process.pid, "folder": str(folder), "name": f"xemu ({folder.name})"}
    if pad_guid:
        status["padSocket"] = pad_endpoint(run / PAD_SOCKET)
    if arguments.emulator_gdb:
        status["emulatorGdbAddress"] = f"localhost:{arguments.emulator_gdb}"
    else:
        status.update(xemu_settings(arguments))
        status["discoveryAddresses"] = [f"localhost:{arguments.launcher_discovery_port}", f"localhost:{arguments.debugger_discovery_port}"]
        status["httpAddress"] = xemu_http_address(arguments)
    # Read by XODK's VS Code extension (the XODK Consoles view): an xemu of this folder runs at these addresses.
    (run / "status.json").write_text(json.dumps(status, indent=4) + "\n")
    if arguments.json:
        print(json.dumps(status), flush=True)
    elif arguments.emulator_gdb:
        say(f"ready: xemu (pid {process.pid}) waits for gdb at localhost:{arguments.emulator_gdb}")
    else:
        # The emulated console boots for about 30 s: "ready" means its debugger and its dashboard's FTP server answer.
        if not getattr(arguments, "no_wait", False):
            if not wait_for_debugger("localhost", arguments.gdb_port, 120):
                say(f"warning: xemu runs, but its debugger did not answer within 120 s (see {run / 'xemu.log'}); a folder whose "
                    f"`xodk xemu setup` stopped before it finished has no debugger: run `xodk xemu setup {folder}` again")
            elif not launcher_discovered(arguments.launcher_discovery_port, 120):
                say(f"warning: xemu runs, but its dashboard did not answer within 120 s (see {run / 'xemu.log'})")
        say(f"ready: xemu (pid {process.pid}). It is a console at these addresses (`xodk xemu settings` writes them into a "
            "title's .vscode/settings.json):")
        for key, value in xemu_settings(arguments).items():
            print(f'    "{key}": "{value}",')
        print(f"    make: XODK_TARGET=xemu (or XODK_CONSOLE={xemu_settings(arguments)['xodk.consoleAddress']} "
              f"XODK_FTP={xemu_settings(arguments)['xodk.ftpAddress']})", flush=True)
        print(f"    HTTP (port 80): http://{xemu_http_address(arguments)}/", flush=True)
        print(f"    FTP for a file manager: ftp://{xemu_settings(arguments)['xodk.ftpAddress']}/", flush=True)
    if pad_guid and not arguments.json:
        named = "" if folder == pathlib.Path(DEFAULT_XEMU_FOLDER).expanduser().resolve() else f" --xemu {folder}"
        print(f"    controller port 1, a virtual pad: `xodk pad{named} press A` (`xodk pad --help`)", flush=True)


def xemu_settings(arguments):
    """The settings that make xemu's forwarded ports look like a console."""
    # No active-mode address: FTP through xemu's NAT works passively, and the tools fall back to active mode by themselves
    # (empty, so a settings.json that had one loses it).
    return {"xodk.consoleAddress": f"localhost:{arguments.gdb_port}", "xodk.ftpAddress": f"localhost:{arguments.ftp_port}",
            "xodk.ftpActiveAddress": ""}


def xemu_http_address(arguments):
    """Where the console's HTTP port 80 is reached from the PC."""
    return f"localhost:{arguments.http_port}"


def set_settings(path, values):
    """Sets keys in a VS Code settings.json (which may have comments): a key's value is replaced where it is, a missing
    key is added at the end."""
    text = path.read_text(encoding="utf-8") if path.exists() else "{\n}\n"
    for key, value in values.items():
        pattern = re.compile(r'("' + re.escape(key) + r'"\s*:\s*)"[^"]*"')
        if pattern.search(text):
            text = pattern.sub(lambda match: match.group(1) + json.dumps(value), text)
        else:
            end = text.rstrip().rfind("}")
            body = text[:end].rstrip()
            separator = "," if body.rstrip().endswith(('"', "}", "]", "e", "l")) and not body.rstrip().endswith("{") else ""
            text = body + separator + f'\n    "{key}": {json.dumps(value)}\n' + text[end:]
    path.write_text(text, encoding="utf-8")


def xemu_write_settings(arguments):
    path = pathlib.Path(arguments.settings)
    set_settings(path, xemu_settings(arguments))
    say(f"{path}: the console is xemu ({', '.join(f'{key} {value}' for key, value in xemu_settings(arguments).items())})")


def with_debugger_section(text):
    """oxos_extensions.ini's text with its [oxos_gdb] section replaced by one that turns the debugger on."""
    kept, skipping = [], False
    for line in text.replace("\r\n", "\n").split("\n"):
        if line.strip().startswith("["):
            skipping = line.strip().lower() == "[oxos_gdb]"
        if not skipping and line.strip():
            kept.append(line)
    return "\r\n".join(kept) + ("\r\n" if kept else "") + EXTENSION_SECTION


def with_xemu_boot_settings(text, dashboard=DASH_PATH):
    """OXOS's oxos_settings.ini for xemu's disk: dashboard is the first one the kernel starts (None: the list as it is),
    and a disc in the tray starts at power-on, as XODK Dash starts no disc by itself. Left to itself the kernel starts
    the disk's own dashboard first, which a base disk's may be one that neither shares the card with the debugger nor
    has an FTP server."""
    if dashboard:
        text = ini_with_section_values(text, "dashboard", {"dashboard_1": dashboard})
    return ini_with_section_values(text, "compatibility", {"launch_dvd_at_boot": "yes"})


def find_sdk_dash():
    """This SDK's XODK Dash: tools/xodk_dash/xodk_dash.xbe above bin/ in an SDK, else in the source tree's build/sdk/xodk;
    None when neither has it."""
    tool = pathlib.Path(__file__).resolve()
    for root in (tool.parent.parent, tool.parents[2] / "build" / "sdk" / "xodk"):
        dash = root / "tools" / "xodk_dash" / "xodk_dash.xbe"
        if dash.is_file():
            return dash
    return None


def set_ini_values(text, values):
    """An INI file's text (keys before any section) with each key of values set: its line rewritten, or added at the end."""
    lines = text.replace("\r\n", "\n").split("\n")
    if lines and lines[-1] == "":
        lines.pop()
    for key, value in values.items():
        for index, line in enumerate(lines):
            if not line.lstrip().startswith((";", "#", "[")) and line.split("=", 1)[0].strip().lower() == key:
                lines[index] = f"{key} = {value}"
                break
        else:
            lines.append(f"{key} = {value}")
    return "\r\n".join(lines) + "\r\n"


OXOS_XEMU_DISK = r"oxos_v[0-9.]+[a-z]?(-[A-Za-z0-9]+)?_xemu_disk\.zip"
OXOS_RELEASES_LISTED = 8


def oxos_releases_with_xemu_disk(listing):
    """The releases of GitHub's listing (newest first) that `xodk xemu setup` can use: published ones with an xemu disk,
    pre-releases included, as tag, prerelease and published (the date)."""
    usable = []
    for release in listing:
        if release.get("draft") or not any(re.fullmatch(OXOS_XEMU_DISK, asset.get("name", "")) for asset in release.get("assets", [])):
            continue
        usable.append({"tag": release.get("tag_name", ""), "prerelease": bool(release.get("prerelease")),
                       "published": (release.get("published_at") or "")[:10]})
    return usable


@functools.lru_cache(maxsize=None)
def oxos_releases():
    """OXOS's newest releases with an xemu disk, newest first (GitHub's /releases/latest leaves pre-releases out, so the
    listing is read instead)."""
    import urllib.request
    address = f"{OXOS_RELEASES}?per_page=30"
    try:
        with urllib.request.urlopen(urllib.request.Request(address, headers={"User-Agent": "xodk"}), timeout=30) as answer:
            listing = json.load(answer)
    except OSError as error:
        fail(f"OXOS's releases could not be listed at {address} ({error}); download a release's files and name them (--help)")
    return oxos_releases_with_xemu_disk(listing)[:OXOS_RELEASES_LISTED]


def newest_oxos_release():
    """The tag of OXOS's newest release with an xemu disk, a pre-release or not."""
    releases = oxos_releases()
    if not releases:
        fail("none of OXOS's releases has an xemu disk; name a release (--oxos-release vX.Y.Z) or its files (--help)")
    return releases[0]["tag"]


def xemu_releases(arguments):
    """Prints the OXOS releases `xodk xemu setup` can take, newest first; the first is its default."""
    releases = oxos_releases()
    if arguments.json:
        print(json.dumps({"releases": releases}), flush=True)
        return
    for index, release in enumerate(releases):
        kind = "pre-release" if release["prerelease"] else "release"
        print(f"{release['tag']:<16} {kind:<12} {release['published']}{'  (default)' if index == 0 else ''}", flush=True)


def oxos_release_asset(choice, pattern, folder, missing=""):
    """A file of an OXOS release: choice is a file on this PC (returned as it is), or the release named (vX.Y.Z, or
    latest: the newest one, a pre-release or not), whose asset matching pattern is downloaded from GitHub into folder
    once and checked against the SHA-256 GitHub lists for it."""
    import hashlib
    import urllib.request
    if pathlib.Path(choice).expanduser().is_file():
        return pathlib.Path(choice).expanduser()
    if choice == "latest":
        choice = newest_oxos_release()
    address = f"{OXOS_RELEASES}/tags/{choice}"
    try:
        with urllib.request.urlopen(urllib.request.Request(address, headers={"User-Agent": "xodk"}), timeout=30) as answer:
            release = json.load(answer)
    except OSError as error:
        fail(f"OXOS's release {choice} could not be found at {address} ({error}); download its files and name them (--help)")
    assets = [asset for asset in release.get("assets", []) if re.fullmatch(pattern, asset["name"])]
    if not assets:
        fail(f"OXOS's release {release.get('tag_name', choice)} has no file like {pattern}{missing}")
    asset = assets[0]
    target = folder / "downloads" / asset["name"]
    if target.exists():
        return target
    target.parent.mkdir(parents=True, exist_ok=True)
    say(f"downloading {asset['name']} ({asset['size'] / 1e6:.1f} MB) from OXOS's release {release.get('tag_name')}")
    digest = hashlib.sha256()
    partial = target.with_name(target.name + ".part")
    try:
        with urllib.request.urlopen(urllib.request.Request(asset["browser_download_url"], headers={"User-Agent": "xodk"}), timeout=60) as answer, \
                open(partial, "wb") as out:
            while chunk := answer.read(1 << 20):
                digest.update(chunk)
                out.write(chunk)
    except OSError as error:
        fail(f"{asset['name']} could not be downloaded ({error})")
    listed = asset.get("digest") or ""
    if listed.startswith("sha256:") and digest.hexdigest() != listed.removeprefix("sha256:"):
        partial.unlink(missing_ok=True)
        fail(f"{asset['name']} does not match the SHA-256 GitHub lists for it")
    os.replace(partial, target)
    return target


# In an xemu folder: what gdb loads for the kernel and the extensions (the debugger's library list names oxoskrnl.elf and
# each NAME.xos, which gdb looks for in its solib-search-path), and the mark of a setup that has not finished. The
# extensions have a folder of their own: they are PE files, which a gdb built for ELF alone (Homebrew's i386-elf-gdb)
# reports an error for at every attach, so that gdb is given the kernel's folder only.
XEMU_SYMBOLS = "symbols"
XEMU_EXTENSION_SYMBOLS = "symbols/extensions"
SETUP_UNFINISHED = "setup.unfinished"


def xemu_exit_report(run, lines=8):
    """Where an xemu that ended by itself left its output, with the last lines of what it and the console's serial port
    wrote."""
    report = [f"see {run / 'xemu.log'} and {run / 'serial.log'}"]
    for name in ("xemu.log", "serial.log"):
        try:
            text = (run / name).read_text(errors="replace")
        except OSError:
            continue
        renderer = re.search(r"^GL_RENDERER: (.*(?:SVGA3D|llvmpipe|VirtualBox|virgl|Parallels).*)$", text, re.MULTILINE | re.IGNORECASE)
        if renderer:
            report.insert(1, f"xemu drew with a virtual machine's or software OpenGL ({renderer.group(1).strip()}): VMware's driver is known "
                             "to crash xemu as the console starts drawing; use a PC with a GPU of its own")
        last = text.splitlines()[-lines:]
        if last:
            report.append(f"{name} ends with:\n" + "\n".join(f"    {line}" for line in last))
    return "\n".join(report)


def unpack_debugger_symbols(release, bios, folder):
    """Unpacks from an OXOS release (a ZipFile) what gdb loads for the kernel of its BIOS image bios
    (OXOS/bios/bios_vX.Y.Z.bin) and for its extensions, into the xemu folder under the names the debugger's library list
    gives them: OXOS/bios/debugger_symbols/oxoskrnl_vX.Y.Z.elf as symbols/oxoskrnl.elf, and each OXOS/extensions/NAME.xos
    in symbols/extensions."""
    version = bios.rpartition("/bios_")[2].removesuffix(".bin")
    kernel = f"OXOS/bios/debugger_symbols/oxoskrnl_{version}.elf"
    (folder / XEMU_EXTENSION_SYMBOLS).mkdir(parents=True, exist_ok=True)
    for name in release.namelist():
        if name == kernel:
            (folder / XEMU_SYMBOLS / "oxoskrnl.elf").write_bytes(release.read(name))
        elif name.startswith("OXOS/extensions/") and re.fullmatch(XEMU_EXTENSION_SYMBOL_FILE, name.rpartition("/")[2]):
            (folder / XEMU_EXTENSION_SYMBOLS / name.rpartition("/")[2]).write_bytes(release.read(name))


def xemu_extensions_ini(text, remote_pad):
    """oxos_extensions.ini's text for xemu's disk: the debugger on, and with remote_pad oxos_usb too, which plays the pad
    the debugger takes from the PC (OXOS's remote pad) as a controller."""
    text = with_debugger_section(text)
    if remote_pad:
        text = ini_with_section_values(text, "oxos_usb", {"extension": "oxos_usb.xos", "enabled": "yes"})
    return text


def xemu_setup(arguments):
    """A folder for debugging in xemu: OXOS's kernel and a copy of a disk with a dashboard, with oxos_gdb turned on
    through the dashboard's FTP server. By default both come from OXOS's newest release, a pre-release or not (its BIOS from oxos_vX.Y.Z.zip,
    and its xemu disk, which has OXOS installed and starts XODK Dash); --bios, --base-disk and --debugger name files on
    this PC instead, and --launcher-xbe installs another dashboard as C:\\OXOS\\apps\\xodk_dash.xbe. With --launcher-iso
    (a disk whose own dashboard has no FTP server), the launcher is the disc and goes on as C:\\OXOS\\apps\\oxos_ftp.xbe."""
    import zipfile
    arguments.xemu = find_xemu(arguments.xemu)
    folder, run, pid_file = xemu_files(arguments.folder)
    folder.mkdir(parents=True, exist_ok=True)
    if running_pid(pid_file) is not None:
        xemu_stop(arguments)
    # Until the debugger is on: a folder left by a setup that stopped part-way has a BIOS and a disk, and would start
    # as a console whose debugger never answers.
    (folder / SETUP_UNFINISHED).write_text("`xodk xemu setup` writes this file and removes it when it has finished.\n")
    shutil.rmtree(folder / XEMU_SYMBOLS, ignore_errors=True)
    if arguments.oxos_release == "latest" and not (arguments.bios and arguments.base_disk):
        arguments.oxos_release = newest_oxos_release()
        say(f"OXOS's newest release is {arguments.oxos_release} (`xodk xemu releases` lists the others, --oxos-release takes one)")
    if arguments.bios:
        shutil.copyfile(arguments.bios, folder / "bios.bin")
    else:
        release = zipfile.ZipFile(oxos_release_asset(arguments.oxos_release, r"oxos_v[0-9.]+[a-z]?(-[A-Za-z0-9]+)?\.zip", folder))
        bioses = [name for name in release.namelist() if re.fullmatch(r"OXOS/bios/bios_v[0-9.]+[a-z]?(-[A-Za-z0-9]+)?\.bin", name)]
        if not bioses:
            fail("the OXOS release has no OXOS/bios/bios_vX.Y.Z.bin")
        (folder / "bios.bin").write_bytes(release.read(bioses[0]))
        unpack_debugger_symbols(release, bioses[0], folder)
    if arguments.debugger:
        # The debugger installed below is the one gdb reads names from.
        (folder / XEMU_EXTENSION_SYMBOLS).mkdir(parents=True, exist_ok=True)
        shutil.copyfile(arguments.debugger, folder / XEMU_EXTENSION_SYMBOLS / "oxos_gdb.xos")
    disk = pathlib.Path(arguments.base_disk) if arguments.base_disk else \
        oxos_release_asset(arguments.oxos_release, OXOS_XEMU_DISK, folder,
                           " (OXOS's xemu disk comes with its releases after v0.6.6; until then name a disk with a dashboard: --base-disk)")
    if zipfile.is_zipfile(disk):
        with zipfile.ZipFile(disk) as archive:
            images = [name for name in archive.namelist() if name.endswith(".qcow2")]
            if not images:
                fail(f"{disk} holds no .qcow2 disk")
            with archive.open(images[0]) as source, open(folder / "hdd.qcow2.part", "wb") as out:
                shutil.copyfileobj(source, out, 1 << 20)
    else:
        shutil.copyfile(disk, folder / "hdd.qcow2.part")
    os.replace(folder / "hdd.qcow2.part", folder / "hdd.qcow2")
    # A new EEPROM, with the HD modes on (make_eeprom, at the start below).
    (folder / "eeprom.bin").unlink(missing_ok=True)
    if arguments.launcher_iso:
        shutil.copyfile(arguments.launcher_iso, folder / "launcher.iso")
    else:
        (folder / "launcher.iso").unlink(missing_ok=True)
    arguments.iso = None
    arguments.emulator_gdb = None
    arguments.no_wait = True  # the debugger is turned on below
    arguments.setting_up = True
    xemu_start(arguments)
    try:
        say("turning oxos_gdb on through the dashboard's FTP server")
        deadline = time.monotonic() + 300
        while True:
            try:
                ftp = open_ftp("127.0.0.1", arguments.ftp_port, XEMU_PC_ADDRESS)
                ftp.pwd()
                break
            except (OSError, EOFError, ftplib.Error):
                if running_pid(pid_file) is None:
                    fail(f"xemu exited before the dashboard's FTP server answered: {xemu_exit_report(run)}")
                if time.monotonic() > deadline:
                    fail("the dashboard's FTP server did not answer in xemu within 5 minutes")
                time.sleep(2)
        with ftp:
            for path in ("/C/OXOS", "/C/OXOS/extensions", "/C/OXOS/apps"):
                make_folder(ftp, path)
            if arguments.debugger:
                with open(arguments.debugger, "rb") as data:
                    ftp.storbinary("STOR /C/OXOS/extensions/oxos_gdb.xos", data)
            # This SDK's dash, unless another is named: the one the disk has may be older than what the SDK's tools need
            # (ftp_passive_ports below came with the SDK after v0.1.8).
            dash = arguments.launcher_xbe or (None if arguments.launcher_iso else find_sdk_dash())
            if not dash and not arguments.launcher_iso:
                say("warning: no SDK's XODK Dash found to install (name one with --launcher-xbe): the disk's own stays, and FTP in "
                    "passive mode through xemu (a file manager) needs a dash newer than 0.1.8")
            if dash:
                target = "oxos_ftp.xbe" if arguments.launcher_iso else "xodk_dash.xbe"
                with open(dash, "rb") as data:
                    ftp.storbinary(f"STOR /C/OXOS/apps/{target}", data)
            if not arguments.launcher_iso:
                dash_ini = []
                try:
                    ftp.retrbinary("RETR /C/OXOS/apps/xodk_dash.ini", dash_ini.append)
                except ftplib.error_perm:
                    pass
                ports = passive_ports(arguments.ftp_passive_ports)
                values = {"ftp_passive_ports": f"{ports[0]}-{ports[-1]}", "ftp_passive_address": XEMU_FTP_PASSIVE_ADDRESS} if ports else {}
                if values:
                    text = set_ini_values(b"".join(dash_ini).decode(errors="replace"), values)
                    ftp.storbinary("STOR /C/OXOS/apps/xodk_dash.ini", io.BytesIO(text.encode()))
            debugger_ini = DEBUGGER_INI.format(wait="yes" if arguments.wait_in else "no",
                                               title_filter=title_filter(arguments.wait_in) if arguments.wait_in else "")
            ftp.storbinary("STOR /C/OXOS/extensions/oxos_gdb.ini", io.BytesIO(debugger_ini.encode()))
            existing = []
            try:
                ftp.retrbinary("RETR /C/OXOS/oxos_extensions.ini", existing.append)
            except ftplib.error_perm:
                pass
            # Where this PC cannot make the virtual pad (no uinput, or no access to it), xemu's controller is driven through
            # OXOS's remote pad.
            ini = xemu_extensions_ini(b"".join(existing).decode(errors="replace"), remote_pad=uinput_problem() is not None)
            ftp.storbinary("STOR /C/OXOS/oxos_extensions.ini", io.BytesIO(ini.encode()))
            # XODK Dash first at power-on (with --launcher-iso the launcher is the disc, which starts by itself).
            settings = with_xemu_boot_settings(read_console_file(ftp, "/C/OXOS/oxos_settings.ini") or "",
                                               None if arguments.launcher_iso else DASH_PATH)
            ftp.storbinary("STOR /C/OXOS/oxos_settings.ini", io.BytesIO(settings.encode()))
    finally:
        xemu_stop(arguments)
    (folder / SETUP_UNFINISHED).unlink(missing_ok=True)
    say(f"set up {folder}: start it with `xodk xemu start {folder}`")


# What `xemu setup` and `xemu start` write into an xemu folder and its run/ (xemu's own logs and sockets with them), the
# OXOS release files setup downloads into downloads/, and what it unpacks from them for gdb into symbols/: all that
# `xemu delete` deletes.
XEMU_INSTANCE_FILES = ("bios.bin", "hdd.qcow2", "hdd.qcow2.part", "eeprom.bin", "launcher.iso", "setup.unfinished", "symbols/oxoskrnl.elf")
XEMU_EXTENSION_SYMBOL_FILE = r"[A-Za-z0-9_.-]+\.xos"
XEMU_RUN_FILES = ("xemu.pid", "status.json", "start.lock", QMP_SOCKET, QMP_PORT, "xemu.toml", "eeprom.toml", "xemu.log", "serial.log", "pad.log")
XEMU_DOWNLOADED_FILE = r"oxos_v[0-9.]+[a-z]?(-[A-Za-z0-9]+)?(_xemu_disk)?\.zip(\.part)?"


def xemu_delete(arguments):
    """Deletes the xemu instance in a folder: the files `xemu setup` and `xemu start` wrote there, by name, then the
    folders that leaves empty (run/, downloads/, symbols/, the folder itself). A file xodk did not write stays, so a folder named
    by mistake loses nothing else. A running xemu is not stopped: the command fails and names `xemu stop`."""
    folder, run, pid_file = xemu_files(arguments.folder)
    pid = running_pid(pid_file)
    if pid is not None:
        fail(f"an xemu of {folder} runs (pid {pid}); stop it first (`xodk xemu stop {folder}`)")
    stop_pad_server(run)  # its PID file and socket go with it
    downloads = folder / "downloads"
    files = [folder / name for name in XEMU_INSTANCE_FILES] + [run / name for name in XEMU_RUN_FILES]
    if downloads.is_dir():
        files += [path for path in downloads.iterdir() if re.fullmatch(XEMU_DOWNLOADED_FILE, path.name)]
    extension_symbols = folder / XEMU_EXTENSION_SYMBOLS
    if extension_symbols.is_dir():
        files += [path for path in extension_symbols.iterdir() if re.fullmatch(XEMU_EXTENSION_SYMBOL_FILE, path.name)]
    deleted = 0
    for path in files:
        if path.is_symlink() or (path.exists() and not path.is_dir()):
            try:
                path.unlink()
            except OSError as error:
                # Windows refuses to delete a file a program holds open.
                fail(f"{path} could not be deleted ({error}); close the program that uses it and run this again")
            deleted += 1
    for directory in (run, downloads, extension_symbols, folder / XEMU_SYMBOLS, folder):
        try:
            # macOS's Finder leaves a .DS_Store in a folder it showed: it goes with a folder that holds nothing else.
            if [entry.name for entry in directory.iterdir()] == [".DS_Store"]:
                (directory / ".DS_Store").unlink()
            directory.rmdir()
        except OSError:
            pass  # not there, or it holds files xodk did not write
    if not deleted:
        say(f"no xemu instance in {folder}")
        return
    say(f"deleted the xemu instance in {folder}")
    if folder.is_dir():
        kept = sorted(entry.name for entry in folder.iterdir())
        say(f"{folder} stays, with what xodk did not write there: {', '.join(kept[:8])}{', ...' if len(kept) > 8 else ''}")


# --- The virtual pad: xemu's controller port 1 driven from a terminal

# xemu reads the PC's SDL gamepads into its emulated Xbox pads. On Linux a pad made through uinput
# (https://docs.kernel.org/input/uinput.html) is one: an Xbox 360 pad's keys and axes under a USB identity of its own,
# with SDL's Xbox 360 mapping given for it. `xodk xemu start --pad` starts a small server (`xodk xemu pad-server`) that
# makes one such pad for the xemu folder, named after the folder, and binds xemu's port 1 to it alone (xemu.toml: SDL's
# GUID of the pad, auto_bind off), so a real pad on the PC or another xemu's virtual pad never takes port 1. Every
# other xemu the tool starts has SDL ignore the virtual pads (xemu_pad_environment). `xodk pad` sends the pad commands
# through the server's unix socket in FOLDER/run/.

UINPUT = "/dev/uinput"
PAD_SOCKET = "pad.sock"
PAD_PID = "pad.pid"
PAD_SERVER_WAIT_SECONDS = 10
# How long the pad server waits for its xemu to start before it gives up, and how often it checks the xemu still runs.
PAD_SERVER_ORPHAN_SECONDS = 120
PAD_SERVER_CHECK_SECONDS = 1.0
DEFAULT_PRESS_SECONDS = 0.5  # xemu runs titles slowly (and stops them for screenshots): shorter presses get lost

# Linux's input events (linux/input-event-codes.h): event types, an Xbox 360 pad's keys and axes as the kernel's xpad
# driver reports them. SDL numbers a pad's buttons in the order of their key codes, so the set must be the whole
# 360 pad's (the guide button included) for SDL's Xbox 360 mapping to fit.
EV_SYN = 0x00
EV_KEY = 0x01
EV_ABS = 0x03
SYN_REPORT = 0
BUS_USB = 0x03
PAD_KEYS = {"A": 0x130, "B": 0x131, "X": 0x133, "Y": 0x134, "LEFT_SHOULDER": 0x136, "RIGHT_SHOULDER": 0x137, "BACK": 0x13A,
            "START": 0x13B, "GUIDE": 0x13C, "LEFT_THUMB": 0x13D, "RIGHT_THUMB": 0x13E}
# axis: (code, minimum, maximum)
PAD_AXES = {"LEFT_X": (0x00, -32768, 32767), "LEFT_Y": (0x01, -32768, 32767), "LEFT_TRIGGER": (0x02, 0, 255),
            "RIGHT_X": (0x03, -32768, 32767), "RIGHT_Y": (0x04, -32768, 32767), "RIGHT_TRIGGER": (0x05, 0, 255),
            "HAT_X": (0x10, -1, 1), "HAT_Y": (0x11, -1, 1)}
# The Xbox pad's buttons on the 360 pad's: xemu gives the 360 pad's left shoulder to the white button and its right
# shoulder to the black one (its default controller mapping).
XBOX_BUTTONS = {"A": "A", "B": "B", "X": "X", "Y": "Y", "BLACK": "RIGHT_SHOULDER", "WHITE": "LEFT_SHOULDER", "START": "START",
                "BACK": "BACK", "LEFT_THUMB": "LEFT_THUMB", "RIGHT_THUMB": "RIGHT_THUMB"}
DPAD_DIRECTIONS = ("UP", "DOWN", "LEFT", "RIGHT")
SIDES = ("LEFT", "RIGHT")
# The virtual pad's USB identity: pid.codes' test product (1209:0001, "pid.codes Test PID" in the USB ID list), which
# no controller a person plugs in carries. SDL's ignore list names devices by these two numbers alone, so an identity
# of the pad's own lets every other xemu the tool starts ignore the virtual pads without losing a real controller: with
# a wired Xbox 360 pad's identity (045E:028E), an xemu with a window, which binds each controller it finds, took the
# virtual pad of another xemu and its presses with it.
PAD_VENDOR = 0x1209
PAD_PRODUCT = 0x0001
PAD_VERSION = 0x0110
# xemu's SDL (SDL 2, linked into xemu 0.8) leaves the devices of this hint alone: VENDOR/PRODUCT pairs in hexadecimal
# with commas between them, or @FILE.
SDL_IGNORE_DEVICES = "SDL_GAMECONTROLLER_IGNORE_DEVICES"
PAD_IGNORE_ENTRY = f"0x{PAD_VENDOR:04x}/0x{PAD_PRODUCT:04x}"
# SDL's mappings from this hint come before its own. The pad's keys and axes are an Xbox 360 pad's as Linux's xpad
# driver reports them, so its mapping is SDL's for that pad, under the virtual pad's identity (its GUID without the
# name's CRC, which fits every folder's pad).
SDL_MAPPINGS = "SDL_GAMECONTROLLERCONFIG"
PAD_MAPPING_CONTROLS = ("a:b0,b:b1,back:b6,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,dpup:h0.1,guide:b8,leftshoulder:b4,leftstick:b9,"
                        "lefttrigger:a2,leftx:a0,lefty:a1,rightshoulder:b5,rightstick:b10,righttrigger:a5,rightx:a3,righty:a4,start:b7,"
                        "x:b2,y:b3,platform:Linux,")

# uinput's ioctls (linux/uinput.h): _IOW('U', n, size) is 0x40000000 | size << 16 | 'U' << 8 | n.
UI_DEV_CREATE = 0x5501
UI_DEV_DESTROY = 0x5502
UI_DEV_SETUP = 0x40000000 | 92 << 16 | 0x5503   # struct uinput_setup: input_id (4 x u16), name[80], ff_effects_max (u32)
UI_ABS_SETUP = 0x40000000 | 28 << 16 | 0x5504   # struct uinput_abs_setup: code (u16, padded to 4), input_absinfo (6 x s32)
UI_SET_EVBIT = 0x40045564
UI_SET_KEYBIT = 0x40045565
UI_SET_ABSBIT = 0x40045567

PAD_USAGE = """commands (BUTTON: A B X Y BLACK WHITE START BACK LEFT_THUMB RIGHT_THUMB; names in any case):
  press BUTTON [SECONDS]        down, held SECONDS (0.5), up
  hold BUTTON SECONDS           the same, SECONDS required
  down BUTTON / up BUTTON       stays down or up
  stick LEFT|RIGHT X Y [SECONDS]  -1 to 1 (X right, Y up), back to the centre after SECONDS when given
  trigger LEFT|RIGHT VALUE [SECONDS]  0 to 1, back to 0 after SECONDS when given
  dpad UP|DOWN|LEFT|RIGHT [SECONDS]   pressed SECONDS (0.5)
  release                       everything back to neutral
  state                         what is held now, as JSON
  play FILE                     a script: one command per line, `wait SECONDS` lines, # comments
  plug / unplug                 the pad plugged in or pulled out (it starts plugged in)
  socket                        the pad server's socket (a console's relay is started first)
--console HOST: a real console instead of xemu, through OXOS's remote pad (the debugger takes the pad's state over UDP 2161
and oxos_usb plays it as a controller on --player's port; both extensions on). A relay started in the background resends
the state every 50 ms while held, and unplugs the pad after 2 minutes at rest."""


def uinput_problem():
    """Why this PC cannot make a virtual pad, or None when it can."""
    if not sys.platform.startswith("linux"):
        return ("the virtual pad needs Linux's uinput. Here `xodk pad` drives a running xemu through OXOS's remote pad instead "
                "(`xodk xemu setup` turns oxos_usb on for it); a person can also play with a real controller or xemu's keyboard "
                "binding (xemu's Input settings).")
    if os.access(UINPUT, os.W_OK):
        return None
    return (f"{UINPUT} is not writable by this user, so no virtual pad can be made (`xodk pad` drives a running xemu through OXOS's "
            "remote pad instead, with oxos_usb on in its disk: `xodk xemu setup` turns it on where it finds no access).\n"
            "  On a desktop session, give the logged-in user access with a udev rule:\n"
            f"    echo 'KERNEL==\"uinput\", SUBSYSTEM==\"misc\", TAG+=\"uaccess\", OPTIONS+=\"static_node=uinput\"' "
            "| sudo tee /etc/udev/rules.d/60-xodk-uinput.rules\n"
            "    sudo udevadm control --reload && sudo udevadm trigger\n"
            "  (the steam-devices package installs the same rule).\n"
            "  Over SSH without a seat (uaccess gives nothing there): a group rule, with the user in group input:\n"
            "    echo 'KERNEL==\"uinput\", SUBSYSTEM==\"misc\", GROUP=\"input\", MODE=\"0660\", OPTIONS+=\"static_node=uinput\"' "
            "| sudo tee /etc/udev/rules.d/60-xodk-uinput.rules\n"
            "    sudo udevadm control --reload && sudo udevadm trigger && sudo usermod -aG input $USER   (then log in again)")


def pad_name(folder):
    """The virtual pad's name, one for each xemu folder: SDL's GUID holds a CRC of the name, so each xemu binds its own pad."""
    import hashlib
    return "XODK virtual pad " + hashlib.sha256(str(folder).encode()).hexdigest()[:12]


def sdl_joystick_guid(name, bus=BUS_USB, vendor=PAD_VENDOR, product=PAD_PRODUCT, version=PAD_VERSION):
    """SDL's joystick GUID for a Linux input device, as xemu names pads in xemu.toml: eight little-endian 16-bit words,
    the bus, the CRC-16 of the name (polynomial 0xA001, as SDL_crc16), the vendor, 0, the product, 0, the version, 0."""
    crc = 0
    for byte in name.encode():
        crc ^= byte
        for _ in range(8):
            crc = (crc >> 1) ^ 0xA001 if crc & 1 else crc >> 1
    return struct.pack("<8H", bus, crc, vendor, 0, product, 0, version, 0).hex()


def pad_mapping():
    """SDL's mapping line for the tool's virtual pads."""
    guid = struct.pack("<8H", BUS_USB, 0, PAD_VENDOR, 0, PAD_PRODUCT, 0, PAD_VERSION, 0).hex()
    return f"{guid},XODK virtual pad,{PAD_MAPPING_CONTROLS}"


def ignores_virtual_pads(environment):
    """Whether an xemu started with environment leaves the tool's virtual pads alone: SDL's ignore list names them."""
    entries = environment.get(SDL_IGNORE_DEVICES, "").lower().replace(" ", "").split(",")
    return PAD_IGNORE_ENTRY in entries


def xemu_pad_environment(environment, own_pad):
    """environment for an xemu the tool starts, by its controllers. With a virtual pad of its own (own_pad), SDL gets
    the pad's mapping, and xemu.toml binds port 1 to that pad alone. Without one, SDL ignores every virtual pad of the
    tool, so an xemu that binds the controllers it finds (one with a window, or with xemu's own settings) keeps a
    person's real ones and never takes a pad made for another xemu. A person's own ignore list is kept and added to;
    one that names a file (@FILE) stays as it is, and `xodk pad` then warns about that xemu."""
    environment = dict(environment)
    if own_pad:
        mappings = environment.get(SDL_MAPPINGS, "")
        environment[SDL_MAPPINGS] = (mappings.rstrip("\n") + "\n" if mappings else "") + pad_mapping()
        return environment
    ignored = environment.get(SDL_IGNORE_DEVICES, "").strip()
    if ignored.startswith("@") or ignores_virtual_pads(environment):
        return environment
    environment[SDL_IGNORE_DEVICES] = (ignored.rstrip(",") + "," if ignored else "") + PAD_IGNORE_ENTRY
    return environment


def binds_new_pads(config_text):
    """Whether an xemu with this xemu.toml binds a controller that appears to a free port: xemu does unless its [input]
    table has auto_bind = false. config_text None is xemu's own settings file, which the tool does not read: taken as
    binding, xemu's default."""
    if config_text is None:
        return True
    table = None
    for line in config_text.splitlines():
        line = line.split("#", 1)[0].strip()
        if line.startswith("["):
            table = line.strip("[] ")
        elif table == "input" and re.fullmatch(r"auto_bind\s*=\s*false", line):
            return False
    return True


def xemus_taking_pads(processes, own_pid, read_config):
    """The xemus among processes that a virtual pad made now would reach, as (pid, what it runs with) pairs: those that
    bind new controllers and were not started to ignore the tool's pads. processes are dicts with pid, program (the
    file it runs), arguments (the command line's words) and environment (None when it cannot be read: taken as not
    ignoring); read_config gives a settings file's text, or None when it cannot be read. own_pid is the xemu the pad is
    for. An AppImage's xemu comes with a helper process that has its command line and runs the AppImage file itself:
    the helper is left out."""
    taking = []
    for process in sorted(processes, key=lambda each: each["pid"]):
        arguments = process["arguments"]
        helper = process["program"].lower().endswith(".appimage") and any(
            other["arguments"] == arguments and other["program"] != process["program"] for other in processes)
        if helper or process["pid"] == own_pid:
            continue
        if process["environment"] is not None and ignores_virtual_pads(process["environment"]):
            continue
        config = arguments[arguments.index("-config_path") + 1] if "-config_path" in arguments[:-1] else None
        if binds_new_pads(read_config(config) if config else None):
            taking.append((process["pid"], config or "xemu's own settings"))
    return taking


def running_xemus():
    """Every xemu process of this PC, from /proc, as xemus_taking_pads takes them (Linux, where the virtual pad is)."""
    processes = []
    for entry in pathlib.Path("/proc").glob("[0-9]*"):
        try:
            arguments = (entry / "cmdline").read_bytes().decode(errors="replace").rstrip("\0").split("\0")
            if not pathlib.PurePosixPath(arguments[0]).name.lower().startswith("xemu"):
                continue
            program = os.readlink(entry / "exe")
        except (OSError, IndexError):
            continue  # it ended meanwhile, or it is not ours to read
        try:
            pairs = (entry / "environ").read_bytes().decode(errors="replace").split("\0")
            environment = dict(pair.split("=", 1) for pair in pairs if "=" in pair)
        except OSError:
            environment = None
        processes.append({"pid": int(entry.name), "program": program, "arguments": arguments, "environment": environment})
    return processes


def read_text_or_none(path):
    try:
        return pathlib.Path(path).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None


def warn_of_xemus_taking_pads(folder, own_pid):
    """Names each running xemu that receives folder's virtual pad's presses besides its own, on the error output: the
    standard output is the command's answer (`state` prints JSON)."""
    for pid, settings in xemus_taking_pads(running_xemus(), own_pid, read_text_or_none):
        print(f"xodk: warning: the xemu with PID {pid} ({settings}) binds every controller it finds and does not ignore XODK's virtual "
              f"pads: it receives the presses sent to {folder} too. Start it with this `xodk xemu start`, or with "
              f"{SDL_IGNORE_DEVICES}={PAD_IGNORE_ENTRY} in its environment.", file=sys.stderr, flush=True)


XEMU_NO_PADS = "[input]\nauto_bind = false\n\n[input.bindings]\nport1 = ''\nport2 = ''\nport3 = ''\nport4 = ''\n"


def xemu_pad_binding(guid):
    """xemu.toml's input tables: port 1 is the pad with this GUID, the other ports empty, newly found pads not bound, and
    pad input taken while xemu's window has no focus (an offscreen xemu never has it: without this, xemu's SDL left
    presses out at random)."""
    return ("[input]\nauto_bind = false\nbackground_input_capture = true\n\n[input.bindings]\nport1_driver = 'usb-xbox-gamepad'\n"
            f"port1 = '{guid}'\nport2 = ''\nport3 = ''\nport4 = ''\n")


class UinputPad:
    """A virtual pad with an Xbox 360 pad's keys and axes, made through /dev/uinput (uinput's UI_DEV_SETUP interface,
    Linux 4.5 on)."""

    def __init__(self, name):
        self.name = name
        self.plugged = False
        self.plug()

    def plug(self):
        """Makes the device (the pad is plugged in, for xemu and for SDL behind it)."""
        if self.plugged:
            return
        self.descriptor = os.open(UINPUT, os.O_WRONLY | os.O_NONBLOCK)
        try:
            fcntl.ioctl(self.descriptor, UI_SET_EVBIT, EV_KEY)
            fcntl.ioctl(self.descriptor, UI_SET_EVBIT, EV_ABS)
            for code in PAD_KEYS.values():
                fcntl.ioctl(self.descriptor, UI_SET_KEYBIT, code)
            for code, minimum, maximum in PAD_AXES.values():
                fcntl.ioctl(self.descriptor, UI_SET_ABSBIT, code)
                fcntl.ioctl(self.descriptor, UI_ABS_SETUP, struct.pack("=H2x6i", code, 0, minimum, maximum, 0, 0, 0))
            fcntl.ioctl(self.descriptor, UI_DEV_SETUP, struct.pack("=4H80sI", BUS_USB, PAD_VENDOR, PAD_PRODUCT, PAD_VERSION, self.name.encode()[:79], 0))
            fcntl.ioctl(self.descriptor, UI_DEV_CREATE)
        except OSError:
            os.close(self.descriptor)
            raise
        self.plugged = True

    def send(self, changes):
        """Writes (kind, code, value) events and the report that ends them; a struct input_event each (a timeval of two
        longs, which the kernel fills in, then type, code and value)."""
        if not self.plugged:
            return
        events = b"".join(struct.pack("@llHHi", 0, 0, kind, code, value) for kind, code, value in changes)
        os.write(self.descriptor, events + struct.pack("@llHHi", 0, 0, EV_SYN, SYN_REPORT, 0))

    def unplug(self):
        """Removes the device (the pad is pulled out)."""
        if not self.plugged:
            return
        self.plugged = False
        try:
            fcntl.ioctl(self.descriptor, UI_DEV_DESTROY)
        finally:
            os.close(self.descriptor)

    def close(self):
        self.unplug()


class PadState:
    """The pad's controls as the server keeps them, and the input events that set them: `set CONTROL VALUE` with a button
    (0 or 1), a d-pad direction (0 or 1), STICK_LEFT_X ... (-1 to 1, Y up) or TRIGGER_LEFT/RIGHT (0 to 1)."""

    def __init__(self, device):
        self.device = device
        self.buttons = {name: 0 for name in XBOX_BUTTONS}
        self.dpad = {name: 0 for name in DPAD_DIRECTIONS}
        self.axes = {f"STICK_{side}_{axis}": 0.0 for side in SIDES for axis in "XY"}
        self.axes.update({f"TRIGGER_{side}": 0.0 for side in SIDES})

    def events(self, control, value):
        if control in self.buttons:
            self.buttons[control] = int(value != 0)
            return [(EV_KEY, PAD_KEYS[XBOX_BUTTONS[control]], self.buttons[control])]
        if control in self.dpad:
            self.dpad[control] = int(value != 0)
            return [(EV_ABS, PAD_AXES["HAT_X"][0], self.dpad["RIGHT"] - self.dpad["LEFT"]),
                    (EV_ABS, PAD_AXES["HAT_Y"][0], self.dpad["DOWN"] - self.dpad["UP"])]
        if control.startswith("STICK_"):
            value = max(-1.0, min(1.0, value))
            self.axes[control] = value
            _, side, axis = control.split("_")
            # evdev's Y grows downwards; the Xbox pad's (and this tool's) grows upwards.
            raw = round((value if axis == "X" else -value) * 32767)
            return [(EV_ABS, PAD_AXES[f"{side}_{axis}"][0], raw)]
        value = max(0.0, min(1.0, value))
        self.axes[control] = value
        return [(EV_ABS, PAD_AXES[control.removeprefix("TRIGGER_") + "_TRIGGER"][0], round(value * 255))]

    def apply(self, words):
        """One request line's words; returns the answer line."""
        if words == ["release"]:
            changes = []
            for control in list(self.buttons) + list(self.dpad):
                changes += self.events(control, 0)
            for control in list(self.axes):
                changes += self.events(control, 0.0)
            self.device.send(changes)
            return "ok"
        if words in (["plug"], ["unplug"]):
            # Pulled out, the pad keeps nothing held; plugged in again, it starts at rest.
            self.apply(["release"])
            getattr(self.device, words[0])()
            return "ok"
        if words == ["state"]:
            held = {"buttons": [name for name, down in self.buttons.items() if down], "dpad": [name for name, down in self.dpad.items() if down],
                    "axes": {name: value for name, value in self.axes.items() if value}, "plugged": getattr(self.device, "plugged", True)}
            return "ok " + json.dumps(held)
        if len(words) == 3 and words[0] == "set" and (words[1] in self.buttons or words[1] in self.dpad or words[1] in self.axes):
            try:
                value = float(words[2])
            except ValueError:
                return f"error {words[2]} is not a number"
            self.device.send(self.events(words[1], value))
            return "ok"
        return "error unknown request: " + " ".join(words)


def pad_listener(path):
    """A pad server's listening socket at path: a unix socket there; on Windows, where Python has none, a TCP port of
    127.0.0.1 that path, a text file, names (127.0.0.1:PORT, written whole before it is there)."""
    path.unlink(missing_ok=True)
    if not WINDOWS:
        server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        server.bind(str(path))
        server.listen(8)
        return server
    server = socket.create_server(("127.0.0.1", 0), backlog=8)
    named = path.with_name(path.name + ".part")
    named.write_text(f"127.0.0.1:{server.getsockname()[1]}")
    os.replace(named, path)
    return server


def pad_endpoint(path):
    """What a client connects to for the pad server at path, as text: the unix socket's path, or on Windows the
    127.0.0.1:PORT its file names (VS Code's Virtual Controller takes either). Raises OSError when there is none."""
    return pathlib.Path(path).read_text().strip() if WINDOWS else str(path)


def connect_pad(path, timeout):
    """A connection to the pad server at path. Raises OSError when none answers."""
    if not WINDOWS:
        connection = socket.socket(socket.AF_UNIX)
        connection.settimeout(timeout)
        try:
            connection.connect(str(path))
        except OSError:
            connection.close()
            raise
        return connection
    host, _, port = pad_endpoint(path).rpartition(":")
    try:
        return socket.create_connection((host, int(port)), timeout)
    except ValueError:
        raise OSError(f"{path} names no port") from None


def serve_pad(path, state, keep_running, accept_timeout=PAD_SERVER_CHECK_SECONDS):
    """Answers requests on the pad server's socket at path (pad_listener; one request per line, an answer line each),
    any number of clients at once, while keep_running() says so."""
    path = pathlib.Path(path)
    server = pad_listener(path)
    clients = {}
    try:
        while True:
            state.clients = len(clients)  # for keep_running: a relay stays while anyone is connected
            if not keep_running():
                break
            readable, _, _ = select.select([server] + list(clients), [], [], accept_timeout)
            for connection in readable:
                if connection is server:
                    client, _ = server.accept()
                    clients[client] = b""
                    continue
                try:
                    data = connection.recv(4096)
                except OSError:
                    data = b""
                if not data:
                    clients.pop(connection)
                    connection.close()
                    continue
                clients[connection] += data
                while b"\n" in clients[connection]:
                    line, _, clients[connection] = clients[connection].partition(b"\n")
                    try:
                        answer = state.apply(line.decode(errors="replace").split())
                    except OSError as error:
                        answer = f"error the pad: {error}"
                    try:
                        connection.sendall(answer.encode() + b"\n")
                    except OSError:
                        break
    finally:
        for connection in clients:
            connection.close()
        server.close()
        path.unlink(missing_ok=True)


def xemu_pad_server(arguments):
    """The pad server of an xemu folder (started by `xodk xemu start --pad`): makes the folder's virtual pad and serves
    FOLDER/run/pad.sock until it is stopped (SIGTERM, `xodk xemu stop`), or the folder's xemu has stopped, or none
    started within two minutes."""
    folder, run, xemu_pid = xemu_files(arguments.folder)
    problem = uinput_problem()
    if problem:
        fail(problem)
    device = UinputPad(pad_name(folder))
    stopping = []
    signal.signal(signal.SIGTERM, lambda number, frame: stopping.append(number))
    started = time.monotonic()
    seen_xemu = []

    def keep_running():
        if stopping:
            return False
        if running_pid(xemu_pid) is not None:
            seen_xemu.append(True)
            return True
        return not seen_xemu and time.monotonic() - started < PAD_SERVER_ORPHAN_SECONDS

    try:
        serve_pad(run / PAD_SOCKET, PadState(device), keep_running)
    finally:
        device.close()
        (run / PAD_PID).unlink(missing_ok=True)


def start_pad_server(folder, run):
    """Starts the folder's pad server, detached, and waits until its socket answers; returns the pad's SDL GUID."""
    stop_pad_server(run)
    log = open(run / "pad.log", "w")
    process = subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__), "xemu", "pad-server", str(folder)], stdin=subprocess.DEVNULL,
                               stdout=log, stderr=subprocess.STDOUT, **detached())
    log.close()
    (run / PAD_PID).write_text(str(process.pid))
    deadline = time.monotonic() + PAD_SERVER_WAIT_SECONDS
    while True:
        try:
            with connect_pad(run / PAD_SOCKET, 2) as probe:
                probe.sendall(b"state\n")
                if probe.makefile().readline().startswith("ok"):
                    break
        except OSError:
            pass
        if process.poll() is not None or time.monotonic() > deadline:
            process.kill()
            fail(f"the virtual pad did not start: {(run / 'pad.log').read_text().strip()}")
        time.sleep(0.1)
    # SDL in xemu finds the pad's event device once udev has made it.
    time.sleep(0.5)
    return sdl_joystick_guid(pad_name(folder))


def stop_pad_server(run):
    """Stops the folder's pad server, if one runs (its pad is removed with it)."""
    pid_file = run / PAD_PID
    pid = running_pid(pid_file)
    if pid is not None:
        stop_process(pid, lambda: running_pid(pid_file) is not None, seconds=5)
    pid_file.unlink(missing_ok=True)
    (run / PAD_SOCKET).unlink(missing_ok=True)


def wants_pad(arguments):
    """Whether `xemu start` makes the virtual pad: --pad and --no-pad decide; by default it is made when xemu runs
    offscreen (no one holds a controller there) and uinput is usable. With a window a person plays: xemu binds the PC's
    real pads as it always does, and its SDL ignores the virtual pads of other xemus (xemu_pad_environment)."""
    if not hasattr(arguments, "pad"):
        return False  # setup's own start
    if arguments.pad is not None:
        if arguments.pad and uinput_problem():
            fail(uinput_problem())
        return arguments.pad
    return not arguments.window and uinput_problem() is None


def parse_seconds(text, what):
    try:
        seconds = float(text)
    except ValueError:
        raise ValueError(f"{what}: {text} is not a number of seconds") from None
    if seconds < 0 or seconds != seconds or seconds == float("inf"):
        raise ValueError(f"{what}: {text} is not a number of seconds")
    return seconds


def parse_number(text, what, low, high):
    try:
        value = float(text)
    except ValueError:
        raise ValueError(f"{what}: {text} is not a number") from None
    if not low <= value <= high:
        raise ValueError(f"{what}: {text} is not between {low:g} and {high:g}")
    return value


def parse_pad_command(words):
    """One pad command's words as steps: ("send", REQUEST) for the pad server, ("wait", SECONDS). Raises ValueError
    with what is wrong."""
    if not words:
        return []
    verb, rest = words[0].lower(), [word.upper() for word in words[1:]]
    text = " ".join(words)

    def button(name):
        if name not in XBOX_BUTTONS:
            raise ValueError(f"{text}: {name or 'a button'} is not one of {' '.join(XBOX_BUTTONS)}")
        return name

    def side(name):
        if name not in SIDES:
            raise ValueError(f"{text}: {name or 'the side'} is not LEFT or RIGHT")
        return name

    def arguments_between(least, most):
        if not least <= len(rest) <= most:
            raise ValueError(f"{text}: {verb} takes {least}" + (f" to {most}" if most != least else "") + " arguments")

    if verb in ("press", "hold"):
        arguments_between(1 if verb == "press" else 2, 2)
        name = button(rest[0])
        seconds = parse_seconds(rest[1], text) if len(rest) == 2 else DEFAULT_PRESS_SECONDS
        return [("send", f"set {name} 1"), ("wait", seconds), ("send", f"set {name} 0")]
    if verb in ("down", "up"):
        arguments_between(1, 1)
        return [("send", f"set {button(rest[0])} {int(verb == 'down')}")]
    if verb == "stick":
        arguments_between(3, 4)
        name = side(rest[0])
        x = parse_number(rest[1], text, -1, 1)
        y = parse_number(rest[2], text, -1, 1)
        steps = [("send", f"set STICK_{name}_X {x:g}"), ("send", f"set STICK_{name}_Y {y:g}")]
        if len(rest) == 4:
            steps += [("wait", parse_seconds(rest[3], text)), ("send", f"set STICK_{name}_X 0"), ("send", f"set STICK_{name}_Y 0")]
        return steps
    if verb == "trigger":
        arguments_between(2, 3)
        name = side(rest[0])
        steps = [("send", f"set TRIGGER_{name} {parse_number(rest[1], text, 0, 1):g}")]
        if len(rest) == 3:
            steps += [("wait", parse_seconds(rest[2], text)), ("send", f"set TRIGGER_{name} 0")]
        return steps
    if verb == "dpad":
        arguments_between(1, 2)
        if rest[0] not in DPAD_DIRECTIONS:
            raise ValueError(f"{text}: {rest[0]} is not one of {' '.join(DPAD_DIRECTIONS)}")
        seconds = parse_seconds(rest[1], text) if len(rest) == 2 else DEFAULT_PRESS_SECONDS
        return [("send", f"set {rest[0]} 1"), ("wait", seconds), ("send", f"set {rest[0]} 0")]
    if verb == "wait":
        arguments_between(1, 1)
        return [("wait", parse_seconds(rest[0], text))]
    if verb in ("release", "state", "plug", "unplug"):
        arguments_between(0, 0)
        return [("send", verb)]
    raise ValueError(f"{text}: {verb} is not a pad command (`xodk pad --help` lists them)")


def parse_pad_script(text):
    """A pad script's steps: one command per line (wait included), blank lines and # comments skipped. Raises
    ValueError naming the line that is wrong."""
    steps = []
    for number, line in enumerate(text.splitlines(), 1):
        words = line.split("#", 1)[0].split()
        if words and words[0].lower() == "play":
            raise ValueError(f"line {number}: a script cannot play another")
        try:
            steps += parse_pad_command(words)
        except ValueError as error:
            raise ValueError(f"line {number}: {error}") from None
    return steps


class PadConnection:
    """A connection to an xemu folder's pad server."""

    def __init__(self, path, timeout=10):
        self.socket = connect_pad(path, timeout)
        self.answers = self.socket.makefile("r")

    def request(self, line):
        self.socket.sendall(line.encode() + b"\n")
        answer = self.answers.readline().strip()
        if not answer.startswith("ok"):
            raise RuntimeError(f"the pad server answered `{answer or 'nothing'}` to `{line}`")
        return answer[3:]

    def close(self):
        self.answers.close()
        self.socket.close()


def run_pad_steps(steps, request, clock=time.monotonic, sleep=time.sleep):
    """Runs the steps: each request sent in order, each wait ending at the script's own time (the start plus every wait
    before it), so a long script does not drift by the time the requests take. Returns the answers that carry text (state)."""
    answers = []
    due = clock()
    for kind, value in steps:
        if kind == "wait":
            due += value
            sleep(max(0.0, due - clock()))
            continue
        answer = request(value)
        if answer:
            answers.append(answer)
    return answers


# --- A real console's pad: OXOS's remote pad (oxos_gdb's OXOS-PAD on UDP 2161, fed to oxos_usb's virtual controller)

# How often the relay sends the pad's whole state: the console unplugs a remote pad after 5 s without one, and a lost
# datagram costs at most this.
REMOTE_PAD_SECONDS = 0.05
# How long a new remote pad takes to be found by the title's USB stack after the relay plugs it in.
REMOTE_PAD_PLUG_SECONDS = 2.0
# The relay stops (unplugging the pad) after this long with the pad at rest and no client connected (a connected client,
# such as VS Code's Virtual Controller, keeps it, and the pad plugged in, however long nothing is pressed).
REMOTE_PAD_IDLE_SECONDS = 120
# OXOS-PAD's names for the pad server's controls: digital buttons in buttons=, analog ones (0-255) and sticks
# (-32768-32767, Y up) as KEY=VALUE.
REMOTE_DIGITAL = {"UP": "up", "DOWN": "down", "LEFT": "left", "RIGHT": "right", "START": "start", "BACK": "back",
                  "LEFT_THUMB": "ls", "RIGHT_THUMB": "rs"}
REMOTE_ANALOG = {"A": "a", "B": "b", "X": "x", "Y": "y", "BLACK": "black", "WHITE": "white"}
REMOTE_STICKS = {"STICK_LEFT_X": "lx", "STICK_LEFT_Y": "ly", "STICK_RIGHT_X": "rx", "STICK_RIGHT_Y": "ry"}


def remote_pad_line(state, player):
    """The OXOS-PAD request for a pad server's state (PadState): its whole state, every control left out at rest."""
    pressed = [REMOTE_DIGITAL[name] for name, down in {**state.buttons, **state.dpad}.items() if down and name in REMOTE_DIGITAL]
    words = [f"OXOS-PAD port={player}"]
    if pressed:
        words.append("buttons=" + "+".join(pressed))
    words += [f"{REMOTE_ANALOG[name]}=255" for name, down in state.buttons.items() if down and name in REMOTE_ANALOG]
    for name, value in state.axes.items():
        if not value:
            continue
        if name.startswith("TRIGGER_"):
            words.append(f"{'lt' if name.endswith('LEFT') else 'rt'}={round(value * 255)}")
        else:
            words.append(f"{REMOTE_STICKS[name]}={round(value * 32767)}")
    return " ".join(words)


class RemotePad:
    """The pad server's device for a real console: every change, and every REMOTE_PAD_SECONDS, the pad's whole state goes
    to the console's debugger as OXOS-PAD; `off` when it ends. The last answer says whether the console took it."""

    def __init__(self, address, port, player):
        self.target = (address, port)
        self.player = player
        self.state = None
        self.answer = ""
        self.unanswered = 0  # sends since the last answer
        self.plugged = True
        self.socket = udp_socket()
        self.socket.setblocking(False)

    def plug(self):
        self.plugged = True
        self.send()

    def unplug(self):
        self.plugged = False
        try:
            self.socket.sendto(f"OXOS-PAD port={self.player} off".encode(), self.target)
        except OSError:
            pass

    def send(self, changes=None):
        if self.state is None or not self.plugged:
            return
        try:
            self.socket.sendto(remote_pad_line(self.state, self.player).encode(), self.target)
            self.unanswered += 1
        except OSError as error:
            self.answer = f"error {error}"
        try:
            while True:
                answer, _ = self.socket.recvfrom(256)
                self.answer = answer.decode(errors="replace").strip()
                self.unanswered = 0
        except (BlockingIOError, OSError):
            pass

    def problem(self):
        """What is wrong with the console's side, in words, or None while it takes the pad."""
        if self.unanswered >= 20:
            return ("the console's debugger does not answer OXOS-PAD: remote pads need OXOS's oxos_gdb with them and oxos_usb on "
                    "(`xodk console extension oxos_usb on --reboot`)")
        if self.answer and not self.answer.endswith((" ok", " off")):
            return f"the console: {self.answer}"
        return None

    def close(self):
        try:
            self.socket.sendto(f"OXOS-PAD port={self.player} off".encode(), self.target)
        except OSError:
            pass
        self.socket.close()


def console_pad_folder(console, player):
    """The relay's folder for a console's pad (its socket, pid and log)."""
    host, port = host_and_port(console, DEBUGGER_PORT)  # one relay a console, however its address is written
    name = re.sub(r"[^A-Za-z0-9.-]", "_", f"{host}_{port}-{player}")
    folder = pathlib.Path("~/.xodk/consoles").expanduser() / name
    folder.mkdir(parents=True, exist_ok=True)
    return folder


class RemotePadState(PadState):
    """PadState whose `state` answer also says what the console last answered."""

    def apply(self, words):
        answer = super().apply(words)
        problem = self.device.problem()
        if problem and words and words[0] == "set":
            return f"error {problem}"
        if words == ["state"] and answer.startswith("ok "):
            held = json.loads(answer[3:])
            held["console"] = self.device.answer or "no answer yet"
            return "ok " + json.dumps(held)
        return answer


def console_pad_relay(arguments):
    """The relay of a console's remote pad (started by `xodk pad --console`): serves FOLDER/pad.sock with the same requests
    as xemu's pad server, and keeps the console's remote pad in step; stops after REMOTE_PAD_IDLE_SECONDS at rest with no
    client, or on SIGTERM, unplugging the pad."""
    host, _ = host_and_port(arguments.console, DEBUGGER_PORT)
    address = socket.gethostbyname(host)
    folder = console_pad_folder(arguments.console, arguments.player)
    device = RemotePad(address, xemu_debugger_discovery_port(arguments.console) or DISCOVERY_PORT, arguments.player)
    state = RemotePadState(device)
    device.state = state
    stopping = []
    signal.signal(signal.SIGTERM, lambda number, frame: stopping.append(number))
    last_use = [time.monotonic()]
    sender_stop = threading.Event()

    def keep_sending():
        while not sender_stop.wait(REMOTE_PAD_SECONDS):
            device.send()

    sender = threading.Thread(target=keep_sending, daemon=True)
    sender.start()

    def keep_running():
        at_rest = not any(state.buttons.values()) and not any(state.dpad.values()) and not any(state.axes.values())
        # In use while something is held or a client (VS Code's Virtual Controller) stays connected.
        if not at_rest or getattr(state, "clients", 0):
            last_use[0] = time.monotonic()
        return not stopping and time.monotonic() - last_use[0] < REMOTE_PAD_IDLE_SECONDS

    try:
        serve_pad(folder / PAD_SOCKET, state, keep_running, accept_timeout=0.5)
    finally:
        sender_stop.set()
        sender.join(timeout=1)
        device.close()


def relay_pid(pid_file):
    """The PID in pid_file when it is a running pad relay, else None."""
    try:
        pid = int(pid_file.read_text())
    except (OSError, ValueError):
        return None
    return pid if process_is(pid, "pad-relay") else None


def start_console_pad_relay(console, player):
    """The socket of the console's pad relay, started (detached) when none runs."""
    folder = console_pad_folder(console, player)
    socket_path = folder / PAD_SOCKET
    if relay_pid(folder / PAD_PID) is not None and socket_path.exists():
        return socket_path
    socket_path.unlink(missing_ok=True)  # a relay that was killed left its own: the new one's is waited for below
    log = open(folder / "pad.log", "w")
    process = subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__), "pad-relay", "--console", console, "--player", str(player)],
                               stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, **detached())
    log.close()
    (folder / PAD_PID).write_text(str(process.pid))
    deadline = time.monotonic() + PAD_SERVER_WAIT_SECONDS
    while time.monotonic() < deadline:
        if socket_path.exists():
            # The relay plugs the pad in at once (its state at rest); the title's USB stack needs a moment to find the new
            # controller, and presses sent before that are lost.
            time.sleep(REMOTE_PAD_PLUG_SECONDS)
            return socket_path
        if process.poll() is not None:
            break
        time.sleep(0.05)
    fail(f"the console's pad relay did not start: {(folder / 'pad.log').read_text().strip()}")


def pad(arguments):
    if arguments.console:
        if arguments.command.lower() == "socket":
            print(pad_endpoint(start_console_pad_relay(arguments.console, arguments.player)), flush=True)
            return
        arguments.socket_path = start_console_pad_relay(arguments.console, arguments.player)
        pad_steps(arguments)
        return
    folder, run, _ = xemu_files(arguments.xemu)
    console = xemu_address(folder, "console")
    if console and uinput_problem():
        # This PC cannot make the virtual pad: the running xemu's controller is driven as a console's, through OXOS's
        # remote pad (the relay finds the folder's forwarded discovery port).
        os.environ["XODK_XEMU_FOLDER"] = str(folder)
        arguments.console = console
        pad(arguments)
        return
    if arguments.command.lower() == "socket":
        # Linux only: elsewhere a running xemu's pad is the relay's above.
        print(run / PAD_SOCKET, flush=True)
        return
    arguments.socket_path = run / PAD_SOCKET
    arguments.xemu_folder = folder
    warn_of_xemus_taking_pads(folder, running_pid(run / "xemu.pid"))
    pad_steps(arguments)


def pad_steps(arguments):
    """Runs a pad command or script against the pad server at arguments.socket_path (xemu's, or a console's relay)."""
    folder = getattr(arguments, "xemu_folder", None)
    words = [arguments.command] + arguments.arguments
    try:
        if arguments.command.lower() == "play":
            if len(arguments.arguments) != 1:
                raise ValueError("play takes one file")
            steps = parse_pad_script(pathlib.Path(arguments.arguments[0]).read_text())
        else:
            steps = parse_pad_command(words)
    except (ValueError, OSError) as error:
        fail(str(error))
    try:
        connection = PadConnection(arguments.socket_path)
    except OSError:
        if folder is None:
            fail(f"the console's pad relay does not answer at {arguments.socket_path}")
        problem = uinput_problem()
        fail(problem if problem else f"no virtual pad runs for the xemu in {folder}: start it with `xodk xemu start {folder} --pad` "
             "(the pad is made by default when xemu runs without its window)")
    try:
        for answer in run_pad_steps(steps, connection.request):
            print(answer, flush=True)
    except (OSError, RuntimeError) as error:
        fail(f"the virtual pad: {error}")
    except KeyboardInterrupt:
        connection.request("release")
    finally:
        connection.close()


# --- VS Code

def vscode(arguments):
    template, out = pathlib.Path(arguments.template), pathlib.Path(arguments.out)
    workspace = out.parent.resolve()
    debug_build = pathlib.Path(arguments.debug_build).resolve()
    # Paths with forward slashes on every system: in a JSON string a Windows path's backslashes would be escapes.
    try:
        debug_build_text = "${workspaceFolder}/" + debug_build.relative_to(workspace).as_posix()
    except ValueError:
        debug_build_text = debug_build.as_posix()
    out.mkdir(parents=True, exist_ok=True)
    for source in sorted(template.glob("*.json")):
        target = out / source.name
        if target.exists():
            say(f"kept {target}")
            continue
        text = source.read_text(encoding="utf-8").replace("@XODK_SDK@", pathlib.Path(arguments.sdk).resolve().as_posix())
        target.write_text(text.replace("@DEBUG_BUILD@", debug_build_text), encoding="utf-8")
        say(f"wrote {target}")


def load_isonator():
    """isonator.py beside this file (bin/ in an SDK, tools/xodk/ in the source tree), loaded by its path: Python run
    with -I does not look beside the script. None when it is not there (a copy of the tool on its own): every other
    command still works."""
    import importlib.util
    path = pathlib.Path(__file__).resolve().parent / "isonator.py"
    if not path.is_file():
        return None
    specification = importlib.util.spec_from_file_location("xodk_isonator", path)
    module = importlib.util.module_from_spec(specification)
    specification.loader.exec_module(module)
    return module


def add_check_limits(parser):
    parser.add_argument("--max-frame-ms", type=float, metavar="MS", help="fail when the longest frame is over MS milliseconds")
    parser.add_argument("--p99-ms", type=float, metavar="MS", help="fail when the 99th-percentile frame is over MS milliseconds")
    parser.add_argument("--max-over-budget", type=int, metavar="N", help="fail when more than N frames are over budget")
    parser.add_argument("--span", action="append", metavar="NAME=MS",
                        help="fail when span NAME's inclusive time a frame is over MS milliseconds (repeatable)")
    parser.add_argument("--counter", action="append", metavar="NAME=VALUE",
                        help="fail when counter NAME's last value is over VALUE (repeatable)")


def whatif_positionals_first(arguments, whatif_parser):
    """`profile whatif`'s arguments with its positionals (the debugger, the switches) ahead of its options: argparse takes
    both positionals at the first one it meets, so switches named after an option were refused."""
    if arguments[:2] != ["profile", "whatif"]:
        return arguments
    positionals = []
    options = []
    rest = arguments[2:]
    index = 0
    while index < len(rest):
        argument = rest[index]
        index += 1
        if not argument.startswith("-") or argument == "-":
            positionals.append(argument)
            continue
        options.append(argument)
        action = whatif_parser._option_string_actions.get(argument)
        if action is not None and action.nargs != 0 and index < len(rest):
            options.append(rest[index])
            index += 1
    return arguments[:2] + positionals + options


def main():
    if WINDOWS:
        # Into a pipe or a file (VS Code, make, a script), Python on Windows writes the PC's own code page and CR LF line
        # ends: UTF-8 and LF there, as on the other systems and as those readers take it. A console is left as it is.
        for stream in (sys.stdout, sys.stderr):
            if not stream.isatty():
                stream.reconfigure(encoding="utf-8", errors="replace", newline="\n")
    parser = argparse.ArgumentParser(prog="xodk", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)

    deploy_parser = commands.add_parser("deploy", help="send a title to the console and start it for the debugger")
    deploy_parser.add_argument("disc")
    deploy_parser.add_argument("--name", required=True, help="the title's folder in the deploy folder")
    deploy_parser.add_argument("--folder", help="the deploy folder, a drive path (default: the console's, else E:\\XODK-DEV)")
    deploy_parser.add_argument("--console", default=console_setting("XODK_CONSOLE"),
                               help="the console's debugger, NAME.local or its debug IP (default: XODK_CONSOLE from the environment or local.mk)")
    deploy_parser.add_argument("--ftp", default=console_setting("XODK_FTP"),
                               help="the FTP server, HOST[:PORT], instead of finding it (default: XODK_FTP from the environment or local.mk)")
    deploy_parser.add_argument("--gdb", help="the debugger, HOST[:PORT] (default: --console, port 2159)")
    deploy_parser.add_argument("--active-address", help="active-mode FTP, the console connecting back to this address")
    deploy_parser.add_argument("--launcher", help="the launcher's XBE on the console (default: XODK Dash, then OXOS's FTP server)")
    deploy_parser.add_argument("--no-wait", action="store_true",
                               help="start the title at once, not waiting for gdb (the debugger's wait is turned off), and return")
    deploy_parser.add_argument("--json", action="store_true", help="print what was sent and started as one line of JSON")
    deploy_parser.add_argument("--timeout", type=float, default=90)
    deploy_parser.set_defaults(run=deploy)

    wait_parser = commands.add_parser("wait", help="wait until the debugger answers (before attaching gdb)")
    wait_parser.add_argument("debugger", help="HOST[:PORT]")
    wait_parser.add_argument("--timeout", type=float, default=60)
    wait_parser.set_defaults(run=wait)

    monitor_parser = commands.add_parser("monitor", help="send a monitor command to the debugger")
    monitor_parser.add_argument("debugger")
    monitor_parser.add_argument("command", nargs="+")
    monitor_parser.set_defaults(run=monitor)

    profile_parser = commands.add_parser("profile", help="the title's profile: record it on the console, report it on the PC")
    profile_commands = profile_parser.add_subparsers(dest="profile_command", required=True)
    capture_parser = profile_commands.add_parser("capture", help="record the running title for some seconds and save a .xprof file")
    capture_common = capture_parser.add_argument_group("common")
    capture_common.add_argument("debugger", nargs="?", help="the debugger's HOST[:PORT] (default: XODK_CONSOLE from the environment or local.mk)")
    capture_common.add_argument("--for", dest="capture_for", choices=sorted(PROFILE_PRESETS),
                                help="preset options and length: quick (5 s), cpu (5 s, samples), draws (2 s, draws and samples), gpu (3 s, one frame), "
                                     "memory (8 s, allocations), hitch (rolling trigger at 25 ms or 1.5 budgets with --budget, samples), "
                                     "counters (5 s, cache counters and samples); default quick")
    capture_common.add_argument("--seconds", type=float, default=None,
                                help="how long to record (default from --for, else 5; with --trigger-frame-ms, seconds of CPU samples kept while waiting)")
    capture_common.add_argument("--symbols", metavar="MAIN_EXE", help="the running title's build/bin/main.exe (default: ./build/bin/main.exe)")
    capture_common.add_argument("--kernel-symbols", metavar="OXOSKRNL_ELF",
                                help="the console's oxoskrnl.elf, to name kernel functions in the CPU samples (default: XODK_KERNEL_SYMBOLS from the environment or local.mk)")
    capture_common.add_argument("--label", metavar="NAME", help="write build/profiles/NAME.xprof (with no --out)")
    capture_common.add_argument("--out", metavar="FILE", help="the capture's file (default: build/profiles/LABEL.xprof with --label, else build/profiles/profile-DATE-TIME.xprof)")
    capture_common.add_argument("--budget", "--budget-ms", dest="budget_ms", type=profile_parse_budget, metavar="MS|FPS",
                                help="the frame budget to judge frames against: milliseconds (33.3) or a frame rate (30fps, 50fps); default: the title's own (profile::SetFrameBudget), else the display's frame period")

    capture_record = capture_parser.add_argument_group("what to record")
    capture_record.add_argument("--draws", action="store_true", default=None,
                                help="record each OpenGL draw's cost by part and the state it sent (about 1.7 microseconds a draw more on a 1.4)")
    capture_record.add_argument("--samples", type=int, nargs="?", const=1000, default=None, metavar="HZ",
                                help="also sample where the processor is, HZ times a second (1000 without HZ; OXOS's sampler, oxos_gdb 1.2.3)")
    capture_record.add_argument("--allocations", action="store_true", default=None,
                                help="record each heap allocation with its stack, to list the memory allocated while recording and never freed by where it "
                                     "was allocated (each allocation copies a 512-byte stack slot)")
    capture_record.add_argument("--counters", metavar="PRESET|EVENT,EVENT", default=None,
                                help="count two Pentium III performance counter events (`xodk profile counters` lists them; needs oxos_gdb 1.2.3 or later and a console with counters)")
    capture_record.add_argument("--frame", nargs="?", const="1", default=None, metavar="N|after-trigger",
                                help="also capture one frame draw by draw: each draw's GPU time and the pixels it wrote (turns --draws on); N is the Nth frame from now (default 1), after-trigger the frame after the rolling-buffer trigger's slow frame")
    capture_record.add_argument("--pictures", action="store_true", default=None,
                                help="a small picture of the screen after each draw of one frame, to step through it (the frame takes far longer)")

    capture_long = capture_parser.add_argument_group("long captures and hitches")
    capture_long.add_argument("--stream", action="store_true",
                              help="fetch events while the title runs, so the capture can be longer than the ring (oxos_gdb 1.2.3 or later)")
    capture_long.add_argument("--from-ring", action="store_true",
                              help="read what the ring already holds without starting a recording (a frozen rolling buffer)")
    capture_long.add_argument("--trigger-frame-ms", type=int, default=None, metavar="MS",
                              help="rolling buffer: wait for a frame longer than MS milliseconds, record --after-frames more frames, then freeze the ring")
    capture_long.add_argument("--keep-recording", action="store_true", help="leave the title recording after the capture")

    capture_limits = capture_parser.add_argument_group("limits")
    add_check_limits(capture_limits)

    capture_trouble = capture_parser.add_argument_group("troubleshooting")
    capture_trouble.add_argument("--walk-report", metavar="FILE",
                                 help="also write, for each sample whose stack walk stopped short, where and why it stopped, as JSON")
    capture_trouble.add_argument("--raw-samples", metavar="FILE",
                                 help="also write the sampler's records as they came (its scan's entries, classed) to FILE as JSON")

    capture_tuning = capture_parser.add_argument_group("tuning (rarely needed)")
    capture_tuning.add_argument("--sample-idle", action="store_true", default=None,
                                help="sample every tick including idle (sampler mode all), for the per-thread CPU rows at 1 ms resolution")
    capture_tuning.add_argument("--sample-depth", type=int, default=0, metavar="KB",
                                help="how far up the stack the sampler's scan reads, 16 to 64 KB (oxos_gdb's depth=; its default is 16)")
    capture_tuning.add_argument("--sample-words", type=int, default=0, metavar="WORDS",
                                help="stack words a sample (up to 128; 16 with a scan, 64 without)")
    capture_tuning.add_argument("--sample-scan", type=int, default=160, metavar="N",
                                help="also keep up to N words found further up the stack (return and stack addresses), for whole stacks; 0: none")
    capture_tuning.add_argument("--frame-draws", type=int, metavar="N",
                                help="the most draws a captured frame measures, 1 to 8191 (default 8191; the report buffer is 16 bytes a slot)")
    capture_tuning.add_argument("--ring-bytes", type=int, help="the ring's size when the capture starts the recording (default 2 MB)")
    capture_tuning.add_argument("--after-frames", type=int, default=2, metavar="N",
                                help="frames recorded after the slow frame before recording freezes (default 2)")
    capture_tuning.add_argument("--timeout", type=float, default=30.0, help="seconds to wait for the slow frame with --trigger-frame-ms (default 30)")
    capture_parser.set_defaults(run=profile_capture)

    features_parser = profile_commands.add_parser("features", help="the debugger's feature list as JSON")
    features_parser.add_argument("debugger", nargs="?", help="the debugger's HOST[:PORT] (default: XODK_CONSOLE from the environment or local.mk)")
    features_parser.set_defaults(run=profile_features)

    auto_parser = profile_commands.add_parser("auto", help="quick capture, classify it, take the one follow-up capture it calls for, print one report")
    auto_parser.add_argument("debugger", nargs="?", help="the debugger's HOST[:PORT] (default: XODK_CONSOLE from the environment or local.mk)")
    auto_parser.add_argument("--for", dest="capture_for", choices=sorted(PROFILE_PRESETS), default="quick",
                             help="the first capture's preset (default quick; follow-ups run only from quick)")
    auto_parser.add_argument("--symbols", metavar="MAIN_EXE", help="the running title's build/bin/main.exe (default: ./build/bin/main.exe)")
    auto_parser.add_argument("--seconds", type=float, help="override the first capture's seconds")
    auto_parser.add_argument("--budget", "--budget-ms", dest="budget_ms", type=profile_parse_budget, metavar="MS|FPS", help="the frame budget as milliseconds (33.3) or a frame rate (30fps)")
    auto_parser.add_argument("--out-dir", metavar="DIR", help="where the captures go (default build/profiles)")
    auto_parser.add_argument("--out", metavar="FILE", help="the first capture's file")
    auto_parser.add_argument("--json", action="store_true", help="the final report as JSON")
    auto_parser.add_argument("--summary", action="store_true", help="a short report: verdict, capture quality, findings, top spans, functions and lines")
    auto_parser.set_defaults(run=profile_auto)
    report_parser = profile_commands.add_parser("report", help="what a .xprof capture says: frames, spans, waits, the GPU, counters")
    report_parser.add_argument("capture", help="a .xprof file from `xodk profile capture`")
    report_parser.add_argument("--budget", "--budget-ms", dest="budget_ms", type=profile_parse_budget, metavar="MS|FPS", help="the frame budget as milliseconds (33.3) or a frame rate (30fps) (default: the capture's, else the display's frame period)")
    report_parser.add_argument("--json", action="store_true", help="the report as JSON")
    report_parser.add_argument("--summary", action="store_true", help="a short report: verdict, capture quality, findings, top spans, functions and lines")
    report_parser.set_defaults(run=profile_report)
    pictures_parser = profile_commands.add_parser("pictures", help="write a capture's pictures of a frame's draws as PNG files")
    pictures_parser.add_argument("capture", help="a .xprof file from `xodk profile capture --pictures`")
    pictures_parser.add_argument("folder", help="where the PNG files go")
    pictures_parser.set_defaults(run=profile_pictures)
    counters_parser = profile_commands.add_parser("counters", help="the Pentium III performance counter events and presets --counters takes")
    counters_parser.set_defaults(run=profile_counters)
    live_parser = profile_commands.add_parser("live", help="follow a running title's frames and span totals without stopping it (oxos_gdb 1.2.3 or later)")
    live_parser.add_argument("debugger", nargs="?", help="the debugger's HOST[:PORT] (default: XODK_CONSOLE from the environment or local.mk)")
    live_parser.add_argument("--symbols", metavar="MAIN_EXE", help="the running title's build/bin/main.exe (default: ./build/bin/main.exe)")
    live_parser.add_argument("--json-lines", action="store_true", help="one JSON object per line: frame summaries and once a second span totals")
    live_parser.add_argument("--seconds", type=float, default=0.0, help="stop after this many seconds (default: run until Ctrl-C)")
    live_parser.add_argument("--budget", "--budget-ms", dest="budget_ms", type=profile_parse_budget, metavar="MS|FPS", help="frame budget as milliseconds (33.3) or a frame rate (30fps) (default: the title's own, profile::SetFrameBudget, else the display's frame period)")
    live_parser.set_defaults(run=profile_live)
    whatif_parser = profile_commands.add_parser("whatif", help="measure what parts of the draws cost on the GPU: switch one part off or down at a time and compare frame times")
    whatif_parser.add_argument("debugger", nargs="?", help="the debugger's HOST[:PORT] (default: XODK_CONSOLE from the environment or local.mk), then switches W1 to W8 or names (default: all)")
    whatif_parser.add_argument("switches", nargs="*", help="switches to measure: W1 to W8 or one-pixel-scissor, tiny-textures, one-combiner-stage, anisotropy-off, nearest-filtering, depth-culling-off, skip-draws, blending-off")
    whatif_parser.add_argument("--symbols", metavar="MAIN_EXE", help="the running title's build/bin/main.exe (default: ./build/bin/main.exe)")
    whatif_parser.add_argument("--frames", type=int, default=60, metavar="N", help="frames measured for each baseline and each switch (default 60)")
    whatif_parser.add_argument("--site", metavar="FILE:LINE", help="limit the switches to the draws called from this line of the title's code")
    whatif_parser.add_argument("--json", action="store_true", help="the table as JSON")
    whatif_parser.set_defaults(run=profile_what_if)
    compare_parser = profile_commands.add_parser("compare", help="two captures' measures side by side with a verdict; --expect and --fail-on-regression for scripts")
    compare_parser.add_argument("captures", nargs="+", help="captures before and after (BEFORE AFTER, or BEFORE... -- AFTER...)")
    compare_parser.add_argument("--json", action="store_true", help="the rows as JSON (with status)")
    compare_parser.add_argument("--expect", action="append", metavar="RULE", help="assert a metric after the change, e.g. span:waves<2ms or frame:average<17ms")
    compare_parser.add_argument("--fail-on-regression", action="store_true", help="exit 1 when a metric regressed beyond the noise band")
    compare_parser.add_argument("--noise", type=float, default=5.0, metavar="PERCENT", help="noise band in percent (default 5)")
    compare_parser.add_argument("--budget", "--budget-ms", dest="budget_ms", type=profile_parse_budget, metavar="MS|FPS", help="frame budget for both reports")
    compare_parser.add_argument("--quiet", action="store_true", help="with --json, print only JSON on standard output")
    compare_parser.set_defaults(run=profile_compare)
    disassemble_parser = profile_commands.add_parser("disassemble",
                                                     help="disassemble a function from main.exe with its samples and counter deltas (1 ms sampling: statistical)")
    disassemble_parser.add_argument("capture", help="a .xprof file from `xodk profile capture --samples`")
    disassemble_parser.add_argument("--function", required=True, metavar="NAME", help="the function to disassemble (as the CPU tables name it)")
    disassemble_parser.add_argument("--symbols", metavar="MAIN_EXE", help="the title's build/bin/main.exe (default: from the capture's titleFolder)")
    disassemble_parser.add_argument("--json", action="store_true", help="the disassembly and counts as JSON")
    disassemble_parser.set_defaults(run=profile_disassemble)
    export_parser = profile_commands.add_parser("export", help="write a capture as Chrome trace JSON, speedscope JSON or folded stacks")
    export_parser.add_argument("capture", help="a .xprof file from `xodk profile capture`")
    export_parser.add_argument("--format", required=True, choices=("chrome", "speedscope", "folded"), help="the output format")
    export_parser.add_argument("--out", metavar="FILE", help="write to FILE instead of standard output")
    export_parser.set_defaults(run=profile_export)
    check_parser = profile_commands.add_parser("check", help="pass or fail a capture against limits; prints the failed limits as JSON")
    check_parser.add_argument("capture", help="a .xprof file from `xodk profile capture`")
    check_parser.add_argument("--budget", "--budget-ms", dest="budget_ms", type=profile_parse_budget, metavar="MS|FPS", help="the frame budget as milliseconds (33.3) or a frame rate (30fps) (default: the capture's)")
    check_parser.add_argument("--limits", metavar="FILE", help="limits file (default: profile_limits.json in the title's folder, else here)")
    check_parser.add_argument("--baseline", metavar="BEFORE", help="before capture: fail when a metric regresses beyond --max-regression")
    check_parser.add_argument("--max-regression", metavar="PERCENT", help="regression allowed against --baseline (default 5%%)")
    add_check_limits(check_parser)
    check_parser.set_defaults(run=profile_check)

    screenshot_parser = commands.add_parser("screenshot", help="save the console's screen as a PNG (through the debugger)")
    screenshot_parser.add_argument("places", nargs="+", metavar="[HOST[:PORT]] OUT.png", help="the debugger, then the PNG to write")
    screenshot_parser.add_argument("--pixels", help="the frame's bytes, read already (with --display)")
    screenshot_parser.add_argument("--display", help="`monitor display`'s answer for --pixels")
    screenshot_parser.add_argument("--wait-for-title", metavar="NAME",
                                   help="first wait until a title whose path holds NAME runs and draws something that is not black")
    screenshot_parser.add_argument("--timeout", type=float, default=60, help="seconds for --wait-for-title")
    screenshot_parser.add_argument("--aspect", choices=["auto", "4:3", "16:9"], default="auto",
                                   help="the shape of a 480-line picture: auto (16:9 when the output or the console's widescreen setting is)")
    screenshot_parser.set_defaults(run=screenshot)

    doctor_parser = commands.add_parser("doctor", help="check this PC, xemu and the consoles on the network, and say what to fix")
    doctor_parser.add_argument("--timeout", type=float, default=2, help="seconds to listen for consoles")
    doctor_parser.set_defaults(run=doctor)

    discover_parser = commands.add_parser("discover", help="find the consoles' launchers and debuggers on this network (JSON)")
    discover_parser.add_argument("--timeout", type=float, default=2, help="seconds to listen for answers")
    discover_parser.add_argument("--save", action="store_true",
                                 help="write the one console found into local.mk (XODK_CONSOLE, XODK_CONSOLE_MAC; XODK_FTP left empty)")
    discover_parser.set_defaults(run=discover)

    log_parser = commands.add_parser("log", help="print the console's debug text as it comes, without stopping the title")
    log_parser.add_argument("debugger", nargs="?", help="the debugger's HOST (default: XODK_CONSOLE from the environment or local.mk)")
    log_parser.add_argument("--all", action="store_true", help="start from the oldest text the debugger keeps (16 KB), not from now")
    log_parser.add_argument("--seconds", type=float, help="stop after this many seconds")
    log_parser.add_argument("--until", metavar="TEXT", help="stop once TEXT has been printed (with --seconds: fail if it does not come)")
    log_parser.add_argument("--grep", metavar="TEXT", help="print only the lines that hold TEXT (a title's own prefix, say)")
    log_parser.add_argument("--timestamps", action="store_true", help="each line after the PC's time it came at (HH:MM:SS.mmm)")
    log_parser.add_argument("--file", metavar="PATH", help="also append the text to PATH (one file across title restarts and runs)")
    log_parser.set_defaults(run=log)

    status_parser = commands.add_parser("status", help="what the debugger says: the title that runs, gdb attached, the wait for gdb")
    status_parser.add_argument("debugger", nargs="?", help="HOST[:PORT] (default: XODK_CONSOLE from the environment or local.mk)")
    status_parser.set_defaults(run=status)

    console_parser = commands.add_parser("console", help="the console's launcher: facts, titles, launch, delete, reboot, deploy folder")
    console_commands = console_parser.add_subparsers(dest="console_command", required=True)
    for name, run in (("info", console_info), ("launch", console_launch), ("delete", console_delete), ("reboot", console_reboot),
                      ("list", console_list), ("dash", console_dash), ("deploy-folder", console_deploy_folder),
                      ("install-dash", console_install_dash), ("poweroff", console_poweroff), ("setup", console_setup), ("extensions", console_extensions),
                      ("extension", console_extension)):
        sub = console_commands.add_parser(name)
        sub.add_argument("--ftp", default=console_setting("XODK_FTP"),
                         help="the launcher's FTP server, HOST[:PORT] (default: XODK_FTP from the environment or local.mk, else found by broadcast)")
        sub.add_argument("--console", default=console_setting("XODK_CONSOLE"),
                         help="the debugger, HOST[:PORT]" + (": it starts the title when the FTP server does not answer" if name in ("launch", "dash") else
                                                             ": picks its console's launcher when several answer"))
        if name == "dash":
            sub.add_argument("--timeout", type=float, default=40, help="seconds for the launchers to come up, together")
        if name == "list":
            sub.add_argument("path", help="a folder on the console (/ for the drives)")
        if name == "deploy-folder":
            sub.add_argument("path", help="one of XODK Dash's title folders, a drive path (F:\\Games)")
        if name == "extension":
            sub.add_argument("extension", help="the extension's name (oxos_gdb is the debugger)")
            sub.add_argument("state", choices=("on", "off"))
            sub.add_argument("--reboot", action="store_true", help="restart the console so the change takes effect")
        if name == "setup":
            sub.add_argument("--dry-run", action="store_true", help="only say what would change")
            sub.add_argument("--no-boot-video", action="store_true", help="turn OXOS's boot video off (about 8 s off each cold boot)")
            sub.add_argument("--debugger", help="an oxos_gdb.xos on this PC to install")
        sub.add_argument("--active-address", help="active-mode FTP, the console connecting back to this address")
        sub.add_argument("--folder", help="the deploy folder, a drive path (default: the console's, else E:\\XODK-DEV)")
        if name in ("launch", "delete"):
            sub.add_argument("name", help="the dev build's folder name" + (", or the path of an XBE or a folder on the console" if name == "launch" else ""))
        sub.set_defaults(run=run)

    isonator = load_isonator()
    if isonator is not None:
        isonator_parser = commands.add_parser("isonator", help="disc images (XISO) and a launcher beside each, so dashboards list and start the title",
                                              description=isonator.__doc__.split("\n\n")[0], epilog="\n\n".join(isonator.__doc__.split("\n\n")[1:]),
                                              formatter_class=argparse.RawDescriptionHelpFormatter)
        isonator.add_arguments(isonator_parser)
        isonator_parser.set_defaults(run=isonator.run)

    xemu_parser = commands.add_parser("xemu", help="xemu for debugging")
    xemu_commands = xemu_parser.add_subparsers(dest="xemu_command", required=True)
    install_parser = xemu_commands.add_parser("install", help="install xemu for this user (Linux: the AppImage; Windows: the zip; macOS: Homebrew)")
    install_parser.add_argument("--version", default="latest", help="xemu's release tag (default: the latest)")
    install_parser.add_argument("--to", help="the program xemu is installed as (default: ~/.local/bin/xemu on Linux, "
                                             "~/.xodk/programs/xemu/xemu.exe on Windows, whose folder the zip is unpacked into)")
    install_parser.set_defaults(run=xemu_install)
    address_parser = xemu_commands.add_parser("address", help="print a running xemu's debugger (console) or FTP (ftp) address")
    address_parser.add_argument("folder", nargs="?", default=DEFAULT_XEMU_FOLDER)
    address_parser.add_argument("which", nargs="?", choices=("console", "ftp"), default="console")
    address_parser.set_defaults(run=xemu_print_address)
    releases_parser = xemu_commands.add_parser("releases", help="list the OXOS releases `xodk xemu setup` can take, newest first")
    releases_parser.add_argument("--json", action="store_true", help="one line of JSON")
    releases_parser.set_defaults(run=xemu_releases)
    for name, run in (("setup", xemu_setup), ("start", xemu_start), ("stop", xemu_stop), ("settings", xemu_write_settings)):
        sub = xemu_commands.add_parser(name)
        if name == "settings":
            sub.add_argument("settings", help="the title's .vscode/settings.json")
        else:
            sub.add_argument("folder", nargs="?" if name == "setup" else None, default=DEFAULT_XEMU_FOLDER if name == "setup" else None)
        sub.add_argument("--xemu", default=os.environ.get("XODK_XEMU", "xemu"))
        sub.add_argument("--ftp-port", type=int, default=XEMU_FTP_PORT, help="the PC's port forwarded to the FTP server's 21 (0: a free one)")
        sub.add_argument("--gdb-port", type=int, default=XEMU_DEBUGGER_PORT, help="the PC's port forwarded to the debugger's 2159 (0: a free one)")
        sub.add_argument("--http-port", type=int, default=XEMU_HTTP_PORT, help="the PC's port forwarded to the console's HTTP port 80 (0: a free one)")
        sub.add_argument("--ftp-passive-ports", default=XEMU_FTP_PASSIVE_PORTS, metavar="FIRST-LAST",
                         help="FTP's passive data ports, forwarded one to one (none: not forwarded, as for scripts running many xemus)")
        sub.add_argument("--lock", help="a lock file xemu holds while it runs (one xemu at a time)")
        sub.add_argument("--xemu-argument", action="append", default=[], help="another argument for xemu, repeatable")
        sub.add_argument("--window", action="store_true", help="show xemu's window (by default it runs offscreen; on macOS it always shows)")
        sub.add_argument("--json", action="store_true", help="start: print the addresses as one line of JSON")
        sub.add_argument("--launcher-discovery-port", type=int, default=XEMU_LAUNCHER_DISCOVERY_PORT,
                         help="the PC's UDP port forwarded to the launcher's discovery port 2161 (0: a free one)")
        sub.add_argument("--debugger-discovery-port", type=int, default=XEMU_DEBUGGER_DISCOVERY_PORT,
                         help="the PC's UDP port forwarded to the debugger's discovery port 2161 (0: a free one)")
        sub.set_defaults(run=run)
        if name == "setup":
            sub.add_argument("--oxos-release", default="latest",
                             help="the OXOS release the BIOS and the disk come from: latest (default: the newest, a pre-release or not) or a tag "
                                  "(v0.6.6; `xodk xemu releases` lists them), downloaded from GitHub")
            sub.add_argument("--bios", help="OXOS's kernel (bios.bin) on this PC, instead of the release's")
            sub.add_argument("--base-disk", help="a disk with a dashboard on this PC (a .qcow2, or a zip holding one), instead of the release's")
            sub.add_argument("--debugger", help="an oxos_gdb.xos to install over the disk's")
            sub.add_argument("--launcher-xbe", help="the dashboard to install as C:\\OXOS\\apps\\xodk_dash.xbe (default: this SDK's XODK Dash; "
                                                    "with --launcher-iso: the launcher, as C:\\OXOS\\apps\\oxos_ftp.xbe)")
            sub.add_argument("--launcher-iso", help="the launcher as the disc, for a disk whose dashboard has no FTP server")
            sub.add_argument("--wait-in", metavar="DRIVE_PATH",
                             help="every title in this folder waits for gdb at its start (default: none; the deploy tool asks for each)")
        if name == "start":
            sub.add_argument("--no-wait", action="store_true", help="return once xemu starts, not once its debugger answers")
            sub.add_argument("--pad", action=argparse.BooleanOptionalAction, default=None,
                             help="a virtual pad on controller port 1 for `xodk pad` (Linux uinput; default: on when xemu runs offscreen and "
                                  "/dev/uinput is writable)")
            sub.add_argument("--iso", help="the disc (default: the launcher)")
            sub.add_argument("--emulator-gdb", type=int, metavar="PORT", help="xemu's own GDB server on PORT (0: a free one), xemu paused at power-on")
    delete_parser = xemu_commands.add_parser("delete", help="delete a stopped xemu's instance: the files xodk wrote in FOLDER")
    delete_parser.add_argument("folder")
    delete_parser.set_defaults(run=xemu_delete)
    pad_server_parser = xemu_commands.add_parser("pad-server", help="the virtual pad of an xemu folder (started by `xemu start --pad`)")
    pad_server_parser.add_argument("folder")
    pad_server_parser.set_defaults(run=xemu_pad_server)
    pad_parser = commands.add_parser("pad", help="drive a controller of xemu (`xodk xemu start --pad`) or of a console (--console)", epilog=PAD_USAGE,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    pad_parser.add_argument("--xemu", default=DEFAULT_XEMU_FOLDER, metavar="FOLDER", help="the xemu folder (default: ~/.xodk/xemu)")
    pad_parser.add_argument("--console", metavar="HOST[:PORT]",
                            help="a real console's debugger instead: OXOS's remote pad (needs oxos_gdb and oxos_usb on)")
    pad_parser.add_argument("--player", type=int, default=1, choices=(1, 2, 3, 4), help="the console's controller port (default 1)")
    pad_parser.add_argument("command", help="press, hold, down, up, stick, trigger, dpad, release, state or play")
    pad_parser.add_argument("arguments", nargs="*")
    pad_parser.set_defaults(run=pad)

    relay_parser = commands.add_parser("pad-relay", help="a console's remote pad relay (started by `xodk pad --console`)")
    relay_parser.add_argument("--console", required=True)
    relay_parser.add_argument("--player", type=int, default=1, choices=(1, 2, 3, 4))
    relay_parser.set_defaults(run=console_pad_relay)
    bridge_parser = commands.add_parser("serial-bridge", help="gdb over the console's serial port, on a local TCP port")
    bridge_parser.add_argument("device", help="the serial device (/dev/ttyUSB0, /dev/serial/by-id/..., /dev/cu.usbserial-...)")
    bridge_parser.add_argument("--port", type=int, default=DEBUGGER_PORT, help="the local port gdb connects to (0: a free one)")
    bridge_parser.add_argument("--baud", type=int, default=115200, choices=SERIAL_BAUD_RATES)
    bridge_parser.add_argument("--status", action="store_true",
                               help="ask once what runs (the title pauses for a moment) and print it as \"status: LINE\"")
    bridge_parser.set_defaults(run=serial_bridge)

    vscode_parser = commands.add_parser("vscode", help="write a title's .vscode/ from the SDK's template")
    vscode_parser.add_argument("template")
    vscode_parser.add_argument("out")
    vscode_parser.add_argument("--sdk", required=True)
    vscode_parser.add_argument("--debug-build", required=True)
    vscode_parser.set_defaults(run=vscode)
    arguments = parser.parse_args(whatif_positionals_first(sys.argv[1:], whatif_parser))
    if arguments.command not in ("xemu", "vscode", "serial-bridge") and (local_setting("XODK_TARGET") or "console") == "xemu":
        folder = local_setting("XODK_XEMU_FOLDER") or DEFAULT_XEMU_FOLDER
        if not xemu_address(folder, "console"):
            fail(f"XODK_TARGET=xemu, but no xemu runs for {folder}: start it with `make xemu` (or `xodk xemu start`)")
    if getattr(arguments, "run", None) is profile_compare and "--" in sys.argv:
        split = sys.argv.index("--")
        after = sys.argv[split + 1:]
        if after and len(arguments.captures) > len(after):
            arguments.before_captures = arguments.captures[:len(arguments.captures) - len(after)]
            arguments.after_captures = arguments.captures[len(arguments.captures) - len(after):]
    arguments.run(arguments)


if __name__ == "__main__":
    try:
        main()
    except ConnectionError as error:
        # What a console or a title answered, or that it did not: said in words, as every other failure is.
        fail(str(error) or "the console did not answer in time")
