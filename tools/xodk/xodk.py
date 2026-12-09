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
  xodk log [HOST] [--all] [--seconds SECONDS] [--until TEXT] [--grep TEXT]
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
  xodk xemu setup [FOLDER] [--oxos-release latest|vX.Y.Z] [--bios BIOS] [--base-disk QCOW2|ZIP] [--debugger OXOS_GDB_XOS]
                  [--launcher-xbe XBE] [--launcher-iso ISO] [--wait-in DRIVE_PATH] [--window]
  xodk xemu start FOLDER [--iso ISO] [--emulator-gdb PORT] [--ftp-port PORT] [--gdb-port PORT] [--http-port PORT]
                  [--ftp-passive-ports FIRST-LAST|none] [--lock FILE] [--window] [--pad|--no-pad]
  xodk xemu stop FOLDER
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
UDP 2161 (OXOS-LOG, oxos_gdb 1.2.1 on): the title is never stopped. --all starts from the oldest text kept; --until TEXT
ends once TEXT came (a test's "NAME: done" line), --seconds bounds the wait.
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
runs offscreen and /dev/uinput is writable) makes a Linux uinput Xbox 360 pad for the folder and binds controller port 1
to it alone; `xemu stop` removes it.
pad: drives that pad from the terminal (`xodk pad press A`, `xodk pad stick LEFT 1 0 0.5`, `xodk pad play FILE`;
`xodk pad --help` lists the commands); FOLDER is ~/.xodk/xemu unless --xemu names another.

Standard library only; every wait has a timeout.
"""
import argparse
import fcntl
import ftplib
import io
import json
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
import termios
import threading
import time
import urllib.parse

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


def xemu_address(folder, which):
    """The running xemu's address in folder (its run/status.json): the debugger (console) or the FTP server (ftp)."""
    try:
        status = json.loads((pathlib.Path(folder).expanduser() / "run" / "status.json").read_text())
        pid = status.get("pid")
        if pid:
            os.kill(int(pid), 0)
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
        self.connection = socket.create_connection((host, port), timeout=timeout)
        self.connection.settimeout(timeout)
        # Each packet waits for its answer: without TCP_NODELAY the acknowledgement and the next packet sit out the
        # delayed-ACK timer, about 45 ms a packet (a screenshot took 82 s in xemu, 5 s with it).
        self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.pending = b""
        self.detached = False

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
            self.pending += more
        body, self.pending = self.pending[:end], self.pending[end + 3:]
        self.connection.sendall(b"+")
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
            connection = socket.create_connection((host, port), timeout=3)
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
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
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
    """The MAC address this PC's ARP table has for address (Linux), or None."""
    try:
        for line in pathlib.Path("/proc/net/arp").read_text().splitlines()[1:]:
            fields = line.split()
            if fields[0] == address:
                return fields[3].lower()
    except OSError:
        pass
    return None


def pick_ftp_server(servers, debugger_host):
    """One server: the only one, or the one on the debugger's console (its MAC address the debugger's with bit 0 of the
    last byte clear)."""
    if len(servers) == 1:
        return servers[0][0]
    try:
        debugger_mac = neighbour_mac(socket.gethostbyname(debugger_host)) if debugger_host else None
    except OSError:
        debugger_mac = None
    if debugger_mac:
        last = int(debugger_mac[-2:], 16) & ~1
        title_mac = debugger_mac[:-2] + f"{last:02x}"
        for ip, mac in servers:
            if mac.lower().replace("-", ":") == title_mac:
                return ip
    fail("several FTP servers answered (" + ", ".join(f"{ip} {mac}" for ip, mac in servers) + "); name one with --ftp")


class ConsoleFtp(ftplib.FTP):
    """ftplib with active mode that names another address in PORT (the PC as an emulated console sees it)."""

    def __init__(self, active_address=None, timeout=30):
        super().__init__(timeout=timeout)
        self.active_address = active_address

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
        servers = discover_ftp_servers(2)
        if not servers:
            if not debugger_host:
                fail("no FTP server answered and no debugger was named (--console)")
            launchers = [arguments.launcher] if arguments.launcher else LAUNCHERS
            for launcher in launchers:
                ask_debugger_for_launcher(debugger_host, debugger_port, arguments.name, launcher, arguments.folder or DEFAULT_DEPLOY_FOLDER,
                                          not arguments.no_wait)
                servers = discover_ftp_servers(arguments.timeout / len(launchers))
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
        clang = pathlib.Path(folder) / "bin" / "clang"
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
                       "unpack LLVM 21.1.8's release to /opt/llvm-21.1.8, install clang-21 lld-21 llvm-21, or set XODK_LLVM")
    good &= check_line(sys.version_info >= (3, 10), f"Python {sys.version.split()[0]}", "Python 3.10 or later")
    check_line(bool(shutil.which(os.environ.get("XODK_GDB", "gdb-multiarch"))), "gdb-multiarch (for debugging from a terminal)",
               "install gdb-multiarch (macOS: brew install gdb, then XODK_GDB=gdb)")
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
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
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
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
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
    except (BlockingIOError, InterruptedError):
        pass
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


def write_log_text(text, grep, pending):
    """Prints the log's text: all of it, or with grep only the whole lines that hold it (pending keeps a line's start)."""
    if not grep:
        sys.stdout.buffer.write(text)
    else:
        pending += text
        *lines, rest = bytes(pending).split(b"\n")
        pending[:] = rest
        for line in lines:
            if grep.encode() in line:
                sys.stdout.buffer.write(line + b"\n")
    sys.stdout.flush()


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
    pending = bytearray()  # with --grep: the start of a line whose end has not come
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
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
            write_log_text(text, arguments.grep, pending)
            seen += text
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
                write_log_text(text, arguments.grep, pending)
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


BAUD_RATES = {9600: termios.B9600, 19200: termios.B19200, 38400: termios.B38400, 57600: termios.B57600, 115200: termios.B115200}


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


def open_serial(device, baud):
    """The device opened raw at baud, 8N1, without flow control or modem lines, and held exclusively (TIOCEXCL: nothing
    else opens it while the bridge runs). A port another process holds is refused, naming it."""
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
    return port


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
        write_all(port, data)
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
                data = os.read(port, 4096)
            except BlockingIOError:
                data = b""  # ready, then nothing to read (another reader of the port took it): not an error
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


def qmp_commands(path, commands, timeout=30):
    """Runs human-monitor commands through xemu's QMP socket; returns their answers."""
    deadline = time.monotonic() + timeout
    while not os.path.exists(path):
        if time.monotonic() > deadline:
            raise TimeoutError("xemu's QMP socket did not appear")
        time.sleep(0.2)
    with socket.socket(socket.AF_UNIX) as connection:
        connection.settimeout(timeout)
        while True:
            try:
                connection.connect(path)
                break
            except OSError:
                if time.monotonic() > deadline:
                    raise
                time.sleep(0.2)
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
        return [execute("human-monitor-command", {"command-line": command}).get("return", "") for command in commands]


def running_pid(pid_file):
    """The PID in pid_file when it is a running xemu, else None."""
    try:
        pid = int(pid_file.read_text())
        command = pathlib.Path(f"/proc/{pid}/cmdline").read_bytes() if pathlib.Path("/proc").exists() else b"xemu"
    except (OSError, ValueError):
        return None
    try:
        os.kill(pid, 0)
    except OSError:
        return None
    return pid if b"xemu" in command else None


def launcher_discovered(port, seconds):
    """Whether the dashboard answers a discovery question through the PC's UDP port forwarded to it within seconds. Asked
    over UDP: TCP connections to xemu's port forward made before the dashboard's FTP server listens are taken by the
    forward and handed on later, where they hold the server's few client slots until they time out."""
    deadline = time.monotonic() + seconds
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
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
        return
    os.kill(pid, signal.SIGTERM)
    for _ in range(100):
        if running_pid(pid_file) is None:
            break
        time.sleep(0.1)
    else:
        os.kill(pid, signal.SIGKILL)
    pid_file.unlink(missing_ok=True)
    (run / "status.json").unlink(missing_ok=True)
    say(f"xemu stopped (pid {pid})")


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
# cask), and ~/.local/bin and ~/Applications, where its Linux AppImage is often kept.
XEMU_PLACES = ("/Applications/xemu.app/Contents/MacOS/xemu", "~/Applications/xemu.app/Contents/MacOS/xemu", "~/.local/bin/xemu",
               "~/Applications/xemu.AppImage", "~/.local/bin/xemu.AppImage")
XEMU_MISSING = "xemu is not installed"


def find_xemu(choice):
    """The xemu to run: choice (--xemu, XODK_XEMU, VS Code's xodk.xemuPath) when it names a program, else xemu on the
    PATH or in one of XEMU_PLACES; stops with how to install it when there is none."""
    for candidate in [choice] + ([] if os.sep in choice else list(XEMU_PLACES)):
        path = pathlib.Path(candidate).expanduser()
        found = str(path) if os.sep in candidate and path.is_file() and os.access(path, os.X_OK) else shutil.which(candidate)
        if found:
            return found
    named = "" if choice == "xemu" else f" at {choice}"
    fail(f"{XEMU_MISSING}{named}. Install it from https://xemu.app (Linux: the AppImage, made executable and named xemu on the "
         "PATH, e.g. ~/.local/bin/xemu; macOS: brew install --cask xemu, or the app in /Applications), or name where it is: "
         "XODK_XEMU=PATH (make), --xemu PATH (xodk), the xodk.xemuPath setting (VS Code). Then run this again.")


XEMU_RELEASES = "https://api.github.com/repos/xemu-project/xemu/releases"


def xemu_install(arguments):
    """Installs xemu for this user: on Linux x86-64 the release's AppImage as ~/.local/bin/xemu, checked against the SHA-256
    GitHub lists for it; on macOS through Homebrew; elsewhere it says where xemu comes from."""
    import urllib.request
    if sys.platform == "darwin":
        if not shutil.which("brew"):
            fail("install Homebrew (https://brew.sh), then run this again, or install xemu from https://xemu.app")
        subprocess.run(["brew", "install", "--cask", "xemu"], check=True, timeout=1800)
        return
    if not sys.platform.startswith("linux") or os.uname().machine != "x86_64":
        fail("install xemu from https://xemu.app, then name it with XODK_XEMU (make) or --xemu (xodk)")
    url = f"{XEMU_RELEASES}/latest" if arguments.version == "latest" else f"{XEMU_RELEASES}/tags/{arguments.version}"
    with urllib.request.urlopen(urllib.request.Request(url, headers={"User-Agent": "xodk"}), timeout=60) as answer:
        release = json.load(answer)
    assets = [asset for asset in release.get("assets", []) if re.search(r"x86_64\.AppImage$", asset["name"]) and "dbg" not in asset["name"]]
    if not assets:
        fail(f"xemu's release {release.get('tag_name')} has no x86_64 AppImage")
    asset = assets[0]
    target = pathlib.Path(arguments.to).expanduser()
    target.parent.mkdir(parents=True, exist_ok=True)
    say(f"downloading {asset['name']} ({release.get('tag_name')}, {asset['size'] / 1e6:.0f} MB)")
    part = target.with_name(target.name + ".part")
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
    part.chmod(0o755)
    os.replace(part, target)
    say(f"installed xemu {release.get('tag_name')} as {target}" + ("" if shutil.which("xemu") or str(target.parent) in os.environ.get("PATH", "")
                                                                   else f" (add {target.parent} to PATH, or set XODK_XEMU)"))


def make_eeprom(xemu, folder):
    """folder's eeprom.bin when there is none: xemu writes a new one when it starts without one (started paused, stopped
    once the file is there), then its video flags get the HD modes, with the user section's checksum written again
    (the sum of its 32-bit words, the carries added back in, inverted; the checksum word counted as 0). A console's
    owner may turn modes off in it later: only a new EEPROM gets them."""
    eeprom = folder / "eeprom.bin"
    if eeprom.exists():
        return
    config = folder / "run" / "eeprom.toml"
    config.parent.mkdir(parents=True, exist_ok=True)
    config.write_text(f"[general]\nshow_welcome = false\n\n[sys.files]\nflashrom_path = '{folder / 'bios.bin'}'\neeprom_path = '{eeprom}'\n")
    process = subprocess.Popen([xemu, "-config_path", str(config), "-S"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               env=dict(os.environ, SDL_VIDEODRIVER="offscreen"), start_new_session=True)
    try:
        deadline = time.monotonic() + 30
        while not (eeprom.exists() and eeprom.stat().st_size == 256):
            if time.monotonic() > deadline:
                fail(f"xemu did not write {eeprom}")
            time.sleep(0.1)
    finally:
        os.killpg(process.pid, signal.SIGTERM)
        try:
            process.wait(10)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.wait(10)
        config.unlink(missing_ok=True)
    data = bytearray(eeprom.read_bytes())
    flags = struct.unpack_from("<I", data, EEPROM_VIDEO_FLAGS)[0] | VIDEO_480P | VIDEO_720P | VIDEO_1080I
    struct.pack_into("<I", data, EEPROM_VIDEO_FLAGS, flags)
    start, end = EEPROM_USER_SECTION
    struct.pack_into("<I", data, start, 0)
    total = 0
    for offset in range(start, end, 4):
        total += struct.unpack_from("<I", data, offset)[0]
        total = (total & 0xFFFFFFFF) + (total >> 32)
    struct.pack_into("<I", data, start, ~total & 0xFFFFFFFF)
    eeprom.write_bytes(data)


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
    # An xemu without a window and without the virtual pad binds no controller: none of the PC's pads (or another xemu's
    # virtual pad) reaches its titles.
    pads = xemu_pad_binding(pad_guid) if pad_guid else (XEMU_NO_PADS if no_pads else "")
    path.write_text("\n".join(lines) + ("\n" + pads if pads else ""))


def xemu_start(arguments):
    arguments.xemu = find_xemu(arguments.xemu)
    folder, run, pid_file = xemu_files(arguments.folder)
    choose_ports(arguments)
    own_config = not (folder / "bios.bin").exists() or not (folder / "hdd.qcow2").exists()
    if own_config and arguments.emulator_gdb:
        say(f"{folder} is not set up: xemu runs with its own settings (its BIOS and disk)")
    elif own_config:
        fail(f"{folder} is not set up; run `xodk xemu setup {folder} ...` first (docs/debugging.md in the SDK)")
    run.mkdir(parents=True, exist_ok=True)
    # One start at a time per folder (a double click starts two at once): held until the new xemu's PID is written.
    starting = open(run / "start.lock", "a")
    deadline = time.monotonic() + 40 * 60  # longer than a start's own wait for --lock
    while True:
        try:
            fcntl.flock(starting, fcntl.LOCK_EX | fcntl.LOCK_NB)
            break
        except BlockingIOError:
            if time.monotonic() > deadline:
                fail(f"another start of {folder} did not finish in 40 minutes")
            time.sleep(0.2)
    if running_pid(pid_file) is not None:
        xemu_stop(arguments)
    iso = pathlib.Path(arguments.iso).resolve() if arguments.iso else folder / "launcher.iso"
    iso = iso if iso.exists() else None
    qmp = run / "qmp.sock"
    qmp.unlink(missing_ok=True)
    pad_guid = None
    if own_config:
        if getattr(arguments, "pad", None):
            say("no virtual pad: xemu runs with its own settings, which bind its controllers")
        command = [arguments.xemu] + (["-dvd_path", str(iso)] if iso else [])
    else:
        config = run / "xemu.toml"
        make_eeprom(arguments.xemu, folder)
        pad_guid = start_pad_server(folder, run) if wants_pad(arguments) else None
        write_xemu_config(config, folder, iso, None if arguments.emulator_gdb else arguments.ftp_port,
                          None if arguments.emulator_gdb else arguments.http_port,
                          range(0) if arguments.emulator_gdb else passive_ports(arguments.ftp_passive_ports), pad_guid,
                          no_pads=not getattr(arguments, "window", False))
        # The console's serial port (the kernel's and the debugger's log) goes to run/serial.log.
        command = [arguments.xemu, "-config_path", str(config), "-qmp", f"unix:{qmp},server,nowait",
                   "-device", "lpc47m157", "-serial", f"file:{run / 'serial.log'}"]
    if arguments.emulator_gdb:
        command += ["-gdb", f"tcp:127.0.0.1:{arguments.emulator_gdb}", "-S"]
    command += arguments.xemu_argument
    lock = None
    if arguments.lock:
        # xemu inherits the lock and holds it while it runs.
        lock = open(arguments.lock, "a")
        say(f"waiting for {arguments.lock}")
        deadline = time.monotonic() + 1800
        while True:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() > deadline:
                    fail(f"{arguments.lock} stayed taken for 30 minutes")
                time.sleep(1)
    # No window on the desktop unless asked: SDL's offscreen driver (xemu still renders on the GPU; pixels through QMP's
    # screendump).
    environment = dict(os.environ)
    if not arguments.window:
        environment["SDL_VIDEODRIVER"] = "offscreen"
    elif environment.get("WAYLAND_DISPLAY") and not environment.get("SDL_VIDEODRIVER"):
        # As a native Wayland client xemu's window gets no title bar on GNOME, so it cannot be moved or resized; under
        # XWayland it is an ordinary window.
        environment["SDL_VIDEODRIVER"] = "x11"
    process = subprocess.Popen(command, stdout=open(run / "xemu.log", "w"), stderr=subprocess.STDOUT, start_new_session=True,
                               pass_fds=[lock.fileno()] if lock else [], env=environment)
    pid_file.write_text(str(process.pid))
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
            answers = qmp_commands(str(qmp), [f"hostfwd_add {XEMU_NETWORK_DEVICE} {forward}" for forward in forwards])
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
        status["padSocket"] = str(run / PAD_SOCKET)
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
                say(f"warning: xemu runs, but its debugger did not answer within 120 s (see {run / 'xemu.log'})")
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
    text = path.read_text() if path.exists() else "{\n}\n"
    for key, value in values.items():
        pattern = re.compile(r'("' + re.escape(key) + r'"\s*:\s*)"[^"]*"')
        if pattern.search(text):
            text = pattern.sub(lambda match: match.group(1) + json.dumps(value), text)
        else:
            end = text.rstrip().rfind("}")
            body = text[:end].rstrip()
            separator = "," if body.rstrip().endswith(('"', "}", "]", "e", "l")) and not body.rstrip().endswith("{") else ""
            text = body + separator + f'\n    "{key}": {json.dumps(value)}\n' + text[end:]
    path.write_text(text)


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


def oxos_release_asset(choice, pattern, folder, missing=""):
    """A file of an OXOS release: choice is a file on this PC (returned as it is), or the release named (latest, vX.Y.Z),
    whose asset matching pattern is downloaded from GitHub into folder once and checked against the SHA-256 GitHub
    lists for it."""
    import hashlib
    import urllib.request
    if pathlib.Path(choice).expanduser().is_file():
        return pathlib.Path(choice).expanduser()
    address = f"{OXOS_RELEASES}/latest" if choice == "latest" else f"{OXOS_RELEASES}/tags/{choice}"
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


def xemu_setup(arguments):
    """A folder for debugging in xemu: OXOS's kernel and a copy of a disk with a dashboard, with oxos_gdb turned on
    through the dashboard's FTP server. By default both come from OXOS's latest release (its BIOS from oxos_vX.Y.Z.zip,
    and its xemu disk, which has OXOS installed and starts XODK Dash); --bios, --base-disk and --debugger name files on
    this PC instead, and --launcher-xbe installs another dashboard as C:\\OXOS\\apps\\xodk_dash.xbe. With --launcher-iso
    (a disk whose own dashboard has no FTP server), the launcher is the disc and goes on as C:\\OXOS\\apps\\oxos_ftp.xbe."""
    import zipfile
    arguments.xemu = find_xemu(arguments.xemu)
    folder, run, pid_file = xemu_files(arguments.folder)
    folder.mkdir(parents=True, exist_ok=True)
    if running_pid(pid_file) is not None:
        xemu_stop(arguments)
    if arguments.bios:
        shutil.copyfile(arguments.bios, folder / "bios.bin")
    else:
        release = zipfile.ZipFile(oxos_release_asset(arguments.oxos_release, r"oxos_v[0-9.]+[a-z]?(-[A-Za-z0-9]+)?\.zip", folder))
        bioses = [name for name in release.namelist() if re.fullmatch(r"OXOS/bios/bios_v[0-9.]+[a-z]?(-[A-Za-z0-9]+)?\.bin", name)]
        if not bioses:
            fail("the OXOS release has no OXOS/bios/bios_vX.Y.Z.bin")
        (folder / "bios.bin").write_bytes(release.read(bioses[0]))
    disk = pathlib.Path(arguments.base_disk) if arguments.base_disk else \
        oxos_release_asset(arguments.oxos_release, r"oxos_v[0-9.]+[a-z]?(-[A-Za-z0-9]+)?_xemu_disk\.zip", folder,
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
            ini = with_debugger_section(b"".join(existing).decode(errors="replace"))
            ftp.storbinary("STOR /C/OXOS/oxos_extensions.ini", io.BytesIO(ini.encode()))
    finally:
        xemu_stop(arguments)
    say(f"set up {folder}: start it with `xodk xemu start {folder}`")


# --- The virtual pad: xemu's controller port 1 driven from a terminal

# xemu reads the PC's SDL gamepads into its emulated Xbox pads. On Linux a pad made through uinput
# (https://docs.kernel.org/input/uinput.html) is one: an Xbox 360 pad's USB IDs, so SDL maps it with its own Xbox 360
# mapping. `xodk xemu start --pad` starts a small server (`xodk xemu pad-server`) that makes one such pad for the xemu
# folder, named after the folder, and binds xemu's port 1 to it alone (xemu.toml: SDL's GUID of the pad, auto_bind
# off), so a real pad on the PC or another xemu's virtual pad never takes port 1. `xodk pad` sends it commands through
# the server's unix socket in FOLDER/run/.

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
# The USB identity of a wired Xbox 360 pad, which SDL maps without a mapping string.
PAD_VENDOR = 0x045E
PAD_PRODUCT = 0x028E
PAD_VERSION = 0x0110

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
        return ("the virtual pad needs Linux's uinput: on macOS and Windows xemu's pad cannot be driven from the terminal. "
                "A person can play with a real controller or xemu's keyboard binding (xemu's Input settings).")
    if os.access(UINPUT, os.W_OK):
        return None
    return (f"{UINPUT} is not writable by this user, so no virtual pad can be made.\n"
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


XEMU_NO_PADS = "[input]\nauto_bind = false\n\n[input.bindings]\nport1 = ''\nport2 = ''\nport3 = ''\nport4 = ''\n"


def xemu_pad_binding(guid):
    """xemu.toml's input tables: port 1 is the pad with this GUID, the other ports empty, newly found pads not bound, and
    pad input taken while xemu's window has no focus (an offscreen xemu never has it: without this, xemu's SDL left
    presses out at random)."""
    return ("[input]\nauto_bind = false\nbackground_input_capture = true\n\n[input.bindings]\nport1_driver = 'usb-xbox-gamepad'\n"
            f"port1 = '{guid}'\nport2 = ''\nport3 = ''\nport4 = ''\n")


class UinputPad:
    """A virtual Xbox 360 pad made through /dev/uinput (uinput's UI_DEV_SETUP interface, Linux 4.5 on)."""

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


def serve_pad(path, state, keep_running, accept_timeout=PAD_SERVER_CHECK_SECONDS):
    """Answers requests on the unix socket at path (one per line, an answer line each), any number of clients at once,
    while keep_running() says so."""
    path = pathlib.Path(path)
    path.unlink(missing_ok=True)
    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    server.bind(str(path))
    server.listen(8)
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
                               stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
    log.close()
    (run / PAD_PID).write_text(str(process.pid))
    deadline = time.monotonic() + PAD_SERVER_WAIT_SECONDS
    while True:
        try:
            with socket.socket(socket.AF_UNIX) as probe:
                probe.settimeout(2)
                probe.connect(str(run / PAD_SOCKET))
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
        os.kill(pid, signal.SIGTERM)
        deadline = time.monotonic() + 5
        while running_pid(pid_file) is not None and time.monotonic() < deadline:
            time.sleep(0.05)
        if running_pid(pid_file) is not None:
            os.kill(pid, signal.SIGKILL)
    pid_file.unlink(missing_ok=True)
    (run / PAD_SOCKET).unlink(missing_ok=True)


def wants_pad(arguments):
    """Whether `xemu start` makes the virtual pad: --pad and --no-pad decide; by default it is made when xemu runs
    offscreen (no one holds a controller there) and uinput is usable. With a window a person plays: xemu binds the PC's
    real pads as it always does."""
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
        self.socket = socket.socket(socket.AF_UNIX)
        self.socket.settimeout(timeout)
        self.socket.connect(str(path))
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
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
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
        os.kill(pid, 0)
        command = pathlib.Path(f"/proc/{pid}/cmdline").read_bytes() if pathlib.Path("/proc").exists() else b"pad-relay"
    except (OSError, ValueError):
        return None
    return pid if b"pad-relay" in command else None


def start_console_pad_relay(console, player):
    """The socket of the console's pad relay, started (detached) when none runs."""
    folder = console_pad_folder(console, player)
    socket_path = folder / PAD_SOCKET
    if relay_pid(folder / PAD_PID) is not None and socket_path.exists():
        return socket_path
    log = open(folder / "pad.log", "w")
    process = subprocess.Popen([sys.executable, "-I", os.path.abspath(__file__), "pad-relay", "--console", console, "--player", str(player)],
                               stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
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
            print(start_console_pad_relay(arguments.console, arguments.player), flush=True)
            return
        arguments.socket_path = start_console_pad_relay(arguments.console, arguments.player)
        pad_steps(arguments)
        return
    folder, run, _ = xemu_files(arguments.xemu)
    if arguments.command.lower() == "socket":
        print(run / PAD_SOCKET, flush=True)
        return
    arguments.socket_path = run / PAD_SOCKET
    arguments.xemu_folder = folder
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
    try:
        debug_build_text = "${workspaceFolder}/" + str(debug_build.relative_to(workspace))
    except ValueError:
        debug_build_text = str(debug_build)
    out.mkdir(parents=True, exist_ok=True)
    for source in sorted(template.glob("*.json")):
        target = out / source.name
        if target.exists():
            say(f"kept {target}")
            continue
        text = source.read_text().replace("@XODK_SDK@", str(pathlib.Path(arguments.sdk).resolve())).replace("@DEBUG_BUILD@", debug_build_text)
        target.write_text(text)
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


def main():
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
    install_parser = xemu_commands.add_parser("install", help="install xemu for this user (Linux: the AppImage; macOS: Homebrew)")
    install_parser.add_argument("--version", default="latest", help="xemu's release tag (default: the latest)")
    install_parser.add_argument("--to", default="~/.local/bin/xemu", help="where the AppImage goes (Linux)")
    install_parser.set_defaults(run=xemu_install)
    address_parser = xemu_commands.add_parser("address", help="print a running xemu's debugger (console) or FTP (ftp) address")
    address_parser.add_argument("folder", nargs="?", default=DEFAULT_XEMU_FOLDER)
    address_parser.add_argument("which", nargs="?", choices=("console", "ftp"), default="console")
    address_parser.set_defaults(run=xemu_print_address)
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
        sub.add_argument("--window", action="store_true", help="show xemu's window (by default it runs offscreen)")
        sub.add_argument("--json", action="store_true", help="start: print the addresses as one line of JSON")
        sub.add_argument("--launcher-discovery-port", type=int, default=XEMU_LAUNCHER_DISCOVERY_PORT,
                         help="the PC's UDP port forwarded to the launcher's discovery port 2161 (0: a free one)")
        sub.add_argument("--debugger-discovery-port", type=int, default=XEMU_DEBUGGER_DISCOVERY_PORT,
                         help="the PC's UDP port forwarded to the debugger's discovery port 2161 (0: a free one)")
        sub.set_defaults(run=run)
        if name == "setup":
            sub.add_argument("--oxos-release", default="latest",
                             help="the OXOS release the BIOS and the disk come from: latest (default) or a tag (v0.6.6), downloaded from GitHub")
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
    bridge_parser.add_argument("--baud", type=int, default=115200, choices=sorted(BAUD_RATES))
    bridge_parser.add_argument("--status", action="store_true",
                               help="ask once what runs (the title pauses for a moment) and print it as \"status: LINE\"")
    bridge_parser.set_defaults(run=serial_bridge)

    vscode_parser = commands.add_parser("vscode", help="write a title's .vscode/ from the SDK's template")
    vscode_parser.add_argument("template")
    vscode_parser.add_argument("out")
    vscode_parser.add_argument("--sdk", required=True)
    vscode_parser.add_argument("--debug-build", required=True)
    vscode_parser.set_defaults(run=vscode)
    arguments = parser.parse_args()
    if arguments.command not in ("xemu", "vscode", "serial-bridge") and (local_setting("XODK_TARGET") or "console") == "xemu":
        folder = local_setting("XODK_XEMU_FOLDER") or DEFAULT_XEMU_FOLDER
        if not xemu_address(folder, "console"):
            fail(f"XODK_TARGET=xemu, but no xemu runs for {folder}: start it with `make xemu` (or `xodk xemu start`)")
    arguments.run(arguments)


if __name__ == "__main__":
    main()
