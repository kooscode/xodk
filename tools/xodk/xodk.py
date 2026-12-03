#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""XODK's host tool: sends a title to a console (or xemu) for the debugger, and runs xemu for debugging.

usage:
  xodk deploy XBOX_DIR --name NAME [--folder DRIVE_PATH] [--console HOST[:PORT]] [--ftp HOST[:PORT]] [--gdb HOST[:PORT]]
              [--active-address ADDRESS] [--launcher PATH] [--no-wait] [--timeout SECONDS]
  xodk wait HOST[:PORT] [--timeout SECONDS]
  xodk monitor HOST[:PORT] COMMAND...
  xodk console info|reboot --ftp HOST[:PORT] [--active-address ADDRESS] [--folder DRIVE_PATH]
  xodk console launch NAME|PATH [--ftp HOST[:PORT]] [--console HOST[:PORT]] [--active-address ADDRESS] [--folder DRIVE_PATH]
  xodk console delete NAME --ftp HOST[:PORT] [--active-address ADDRESS] [--folder DRIVE_PATH]
  xodk console list PATH --ftp HOST[:PORT] [--active-address ADDRESS]
  xodk console dash [--ftp HOST[:PORT]] [--console HOST[:PORT]] [--active-address ADDRESS] [--timeout SECONDS]
  xodk serial-bridge DEVICE [--port PORT] [--baud BAUD]
  xodk xemu setup FOLDER --bios BIOS --debugger OXOS_GDB_XOS --launcher-iso ISO --launcher-xbe XBE --base-disk QCOW2
                  [--wait-in DRIVE_PATH]
  xodk xemu start FOLDER [--iso ISO] [--emulator-gdb PORT] [--ftp-port PORT] [--gdb-port PORT] [--lock FILE] [--window]
  xodk xemu stop FOLDER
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
  - --no-wait: return once the title is started.
console: the launcher's FTP side for XODK's VS Code extension: `info` prints its SITE INFO facts and the dev builds in
the deploy folder as JSON, `launch` starts a dev build or any XBE or folder by its path (F:\\Games\\x\\default.xbe, a
folder's default.xbe) through the launcher's FTP server, or through the debugger (`monitor launch`) when the launcher
does not answer, `dash` starts XODK Debug Dash the same way (ending the title that runs; OXOS's FTP server when the
dash is not installed), `delete` removes a dev build, `list` lists a folder as JSON, `reboot` restarts the console.
serial-bridge: gdb over the console's serial port (a USB serial adapter on a debug kit's or a Super I/O's COM1, 115200 8N1),
for titles that hold the network card for themselves: gdb connects to 127.0.0.1:PORT (0: a free one, printed); the
debugger's packets go to gdb and the console's log lines are printed here. --status asks once at the start what runs
(`monitor info`; the title pauses for a moment and resumes).
wait: returns once the debugger answers a packet: gdb connecting before that can stall in xemu's port forward.
monitor: sends gdb's `monitor COMMAND` to the debugger and prints its answer (e.g. `xodk monitor oxos-gdb.local wait on`).
vscode: the SDK's VS Code files (TEMPLATE, the SDK's vscode/) into OUT (a title's .vscode/) with the SDK's path and the
title's debug build folder filled in; files already in OUT stay as they are.
xemu: a console made of xemu. `setup` once makes FOLDER (OXOS's kernel, a copy of a disk with oxos_gdb at the fixed
10.0.2.100, the launcher as the disc); `start` runs it with its FTP server and debugger forwarded to PC ports and prints
the console settings that reach them (`settings` writes them into a title's .vscode/settings.json; FOLDER/run/status.json
has them for XODK's VS Code extension, --json prints them); then deploy and
attach as to any console. --emulator-gdb runs a disc under xemu's own GDB server instead.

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
import subprocess
import sys
import termios
import threading
import time

DEBUGGER_PORT = 2159
DISCOVERY_PORT = 2161
# XODK Dash answers "XODK?" with "xodk_dash KEY=VALUE;..."; OXOS's FTP server "OXOS?" with "oxos_ftp MAC IP".
DISCOVERY_QUESTIONS = (b"XODK?", b"OXOS?")
FTP_PORT = 21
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
# UDP: the PC's ports forwarded to the discovery port 2161 of the launcher (XODK Dash answers "XODK?") and of the
# debugger (OXOS's oxos_gdb answers "OXOS-GDB?"): a broadcast does not cross xemu's NAT, so the questions go there.
XEMU_LAUNCHER_DISCOVERY_PORT = 12161
XEMU_DEBUGGER_DISCOVERY_PORT = 12162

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

class RemoteDebugger:
    """A connection to a gdb stub: packets with checksums and acknowledgements, from GDB's documentation."""

    def __init__(self, host, port, timeout=10):
        self.connection = socket.create_connection((host, port), timeout=timeout)
        self.connection.settimeout(timeout)
        self.pending = b""

    def close(self):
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
        body = b""
        while (byte := self._read_byte()) != b"#":
            body += byte
        self._read_byte()
        self._read_byte()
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

    def detach(self):
        self.send(b"D")
        try:
            self.reply()
        except (socket.timeout, ConnectionError):
            pass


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


def open_ftp(host, port, active_address):
    ftp = ConsoleFtp(active_address)
    ftp.connect(host, port)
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


def ask_debugger_for_launcher(host, port, name, launcher, folder):
    """Makes the title wait for gdb at its start and starts the launcher, through the debugger."""
    say(f"no launcher's FTP server answered; asking {debugger_name(host, port)} to start {launcher}")
    try:
        debugger = RemoteDebugger(host, port)
    except OSError as error:
        fail(f"{debugger_name(host, port)} does not answer ({error})")
    try:
        debugger.stop()
        for command in (f"title {title_filter(folder)}{name}\\", "wait on", f"launch {launcher}"):
            text, accepted = debugger.monitor(command)
            if not accepted:
                fail(f"the debugger refused `monitor {command}`: {text.strip()}")
        debugger.detach()
    except (OSError, ConnectionError) as error:
        fail(f"{debugger_name(host, port)} did not answer ({error or 'timed out'})")
    finally:
        debugger.close()


def ftp_answers(host, port, active_address, seconds=5):
    """Whether the FTP server at host:port takes a connection within seconds."""
    deadline = time.monotonic() + seconds
    while True:
        try:
            with ConsoleFtp(active_address, timeout=5) as ftp:
                ftp.connect(host, port)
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
        ftp_host, ftp_port = host_and_port(arguments.ftp, FTP_PORT)
        # A title that holds the network card (debugged over serial) leaves no launcher there: the debugger starts one.
        # First the launcher gets LAUNCHER_GRACE_SECONDS, for one still starting (a console or xemu just booted).
        if debugger_host and not ftp_answers(ftp_host, ftp_port, arguments.active_address, min(LAUNCHER_GRACE_SECONDS, arguments.timeout / 2)):
            launchers = [arguments.launcher] if arguments.launcher else LAUNCHERS
            for launcher in launchers:
                ask_debugger_for_launcher(debugger_host, debugger_port, arguments.name, launcher, arguments.folder or DEFAULT_DEPLOY_FOLDER)
                if ftp_answers(ftp_host, ftp_port, arguments.active_address, arguments.timeout / len(launchers)):
                    break
    else:
        servers = discover_ftp_servers(2)
        if not servers:
            if not debugger_host:
                fail("no FTP server answered and no debugger was named (--console)")
            launchers = [arguments.launcher] if arguments.launcher else LAUNCHERS
            for launcher in launchers:
                ask_debugger_for_launcher(debugger_host, debugger_port, arguments.name, launcher, arguments.folder or DEFAULT_DEPLOY_FOLDER)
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
        remove_folder(ftp, target)
        files = upload_folder(ftp, disc, target)
        # XODK Dash shares the card, so its console's debugger answers now: the title is to wait for gdb at its start.
        # XODK Dash says "installed" (loaded, no gdb connected); dashes before 2026-11-29 said "listening".
        if debugger_host and not arguments.no_wait and facts.get("debugger") in ("installed", "listening"):
            prepare_debugger(debugger_host, debugger_port, arguments.name, folder)
        say(f"{files} files sent in {time.monotonic() - started:.1f} s; starting {arguments.name}\\default.xbe")
        ftp.sendcmd(f"SITE LAUNCH {target}")
    if arguments.no_wait or not debugger_host:
        return
    if not wait_for_debugger(debugger_host, debugger_port, arguments.timeout):
        fail(f"the debugger at {debugger_host}:{debugger_port} did not answer within {arguments.timeout:.0f} s")
    say(f"the debugger answers at {debugger_host}:{debugger_port} ({time.monotonic() - started:.1f} s)")


# --- The console's launcher, for the VS Code extension: its facts, its dev builds, launching, deleting, rebooting

def open_console_ftp(arguments):
    host, port = host_and_port(arguments.ftp, FTP_PORT)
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


def console_info(arguments):
    """Prints the launcher's facts (SITE INFO) and the dev builds in the deploy folder as one line of JSON."""
    with open_console_ftp(arguments) as ftp:
        facts = console_facts(ftp)
        folder, remote = remote_deploy_folder(arguments, facts)
        builds = []
        try:
            builds = sorted(name for name, entry in ftp.mlsd(remote) if entry.get("type") == "dir" and name not in (".", ".."))
        except ftplib.Error:
            pass
        print(json.dumps({"facts": facts, "deployFolder": folder, "builds": builds, "greeting": ftp.getwelcome()}), flush=True)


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
    return any(server[0] == address or address.startswith("127.") for server in servers)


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


def monitor(arguments):
    host, port = host_and_port(arguments.debugger, DEBUGGER_PORT)
    debugger = RemoteDebugger(host, port)
    try:
        debugger.stop()
        text, accepted = debugger.monitor(" ".join(arguments.command))
        print(text, end="" if text.endswith("\n") or not text else "\n")
        debugger.detach()
    except (OSError, ConnectionError) as error:
        fail(f"{debugger_name(host, port)} did not answer ({error or 'timed out'})")
    finally:
        debugger.close()
    sys.exit(0 if accepted else 1)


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
                write_all(port, held)
            held = b""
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
                            write_all(port, held)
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
                write_all(port, data)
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


def xemu_stop(arguments):
    _, run, pid_file = xemu_files(arguments.folder)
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
    for name, kind in (("ftp_port", socket.SOCK_STREAM), ("gdb_port", socket.SOCK_STREAM),
                       ("launcher_discovery_port", socket.SOCK_DGRAM), ("debugger_discovery_port", socket.SOCK_DGRAM)):
        if getattr(arguments, name, None) == 0:
            setattr(arguments, name, free_port(kind))
    if getattr(arguments, "emulator_gdb", None) == 0:
        arguments.emulator_gdb = free_port()


def write_xemu_config(path, folder, iso, ftp_port):
    lines = [
        "[general]", "show_welcome = false", "skip_boot_anim = true", "",
        "[sys.files]",
        f"flashrom_path = '{folder / 'bios.bin'}'",
        f"eeprom_path = '{folder / 'eeprom.bin'}'",
        f"hdd_path = '{folder / 'hdd.qcow2'}'",
        f"dvd_path = '{iso}'" if iso else "dvd_path = ''", "",
        "[net]", "enable = true", "backend = 'nat'",
        "[net.nat]",
        f"forward_ports = [{{host = {ftp_port}, guest = {FTP_PORT}, protocol = 'tcp'}}]" if ftp_port else "forward_ports = []", ""]
    path.write_text("\n".join(lines))


def xemu_start(arguments):
    folder, run, pid_file = xemu_files(arguments.folder)
    choose_ports(arguments)
    own_config = not (folder / "bios.bin").exists() or not (folder / "hdd.qcow2").exists()
    if own_config and arguments.emulator_gdb:
        say(f"{folder} is not set up: xemu runs with its own settings (its BIOS and disk)")
    elif own_config:
        fail(f"{folder} is not set up; run `xodk xemu setup {folder} ...` first (docs/debugging.md in the SDK)")
    if running_pid(pid_file) is not None:
        xemu_stop(arguments)
    run.mkdir(parents=True, exist_ok=True)
    iso = pathlib.Path(arguments.iso).resolve() if arguments.iso else folder / "launcher.iso"
    qmp = run / "qmp.sock"
    qmp.unlink(missing_ok=True)
    if own_config:
        command = [arguments.xemu, "-dvd_path", str(iso)]
    else:
        config = run / "xemu.toml"
        write_xemu_config(config, folder, iso, None if arguments.emulator_gdb else arguments.ftp_port)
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
    process = subprocess.Popen(command, stdout=open(run / "xemu.log", "w"), stderr=subprocess.STDOUT, start_new_session=True,
                               pass_fds=[lock.fileno()] if lock else [], env=environment)
    pid_file.write_text(str(process.pid))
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
        raise
    status = {"pid": process.pid, "folder": str(folder), "name": f"xemu ({folder.name})"}
    if arguments.emulator_gdb:
        status["emulatorGdbAddress"] = f"localhost:{arguments.emulator_gdb}"
    else:
        status.update(xemu_settings(arguments))
        status["discoveryAddresses"] = [f"localhost:{arguments.launcher_discovery_port}", f"localhost:{arguments.debugger_discovery_port}"]
    # Read by XODK's VS Code extension (the XODK Consoles view): an xemu of this folder runs at these addresses.
    (run / "status.json").write_text(json.dumps(status, indent=4) + "\n")
    if arguments.json:
        print(json.dumps(status), flush=True)
    elif arguments.emulator_gdb:
        say(f"ready: xemu (pid {process.pid}) waits for gdb at localhost:{arguments.emulator_gdb}")
    else:
        say(f"ready: xemu (pid {process.pid}). It is a console at these addresses (`xodk xemu settings` writes them into a "
            "title's .vscode/settings.json):")
        for key, value in xemu_settings(arguments).items():
            print(f'    "{key}": "{value}",')
        print(f"    make: XODK_CONSOLE={xemu_settings(arguments)['xodk.consoleAddress']} XODK_FTP={xemu_settings(arguments)['xodk.ftpAddress']} "
              f"XODK_FTP_ACTIVE={XEMU_PC_ADDRESS}", flush=True)


def xemu_settings(arguments):
    """The settings that make xemu's forwarded ports look like a console."""
    return {"xodk.consoleAddress": f"localhost:{arguments.gdb_port}", "xodk.ftpAddress": f"localhost:{arguments.ftp_port}",
            "xodk.ftpActiveAddress": XEMU_PC_ADDRESS}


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


def xemu_setup(arguments):
    """A folder for debugging in xemu: OXOS's kernel, a copy of a disk with oxos_gdb installed and enabled on it, and
    the launcher (OXOS's FTP server) as the disc. The files go onto the disk through the launcher's own FTP server."""
    folder, run, pid_file = xemu_files(arguments.folder)
    folder.mkdir(parents=True, exist_ok=True)
    if running_pid(pid_file) is not None:
        xemu_stop(arguments)
    shutil.copyfile(arguments.bios, folder / "bios.bin")
    shutil.copyfile(arguments.launcher_iso, folder / "launcher.iso")
    shutil.copyfile(arguments.base_disk, folder / "hdd.qcow2.part")
    os.replace(folder / "hdd.qcow2.part", folder / "hdd.qcow2")
    arguments.iso = None
    arguments.emulator_gdb = None
    xemu_start(arguments)
    try:
        say("installing oxos_gdb and the launcher on the disk")
        deadline = time.monotonic() + 120
        while True:
            try:
                ftp = open_ftp("127.0.0.1", arguments.ftp_port, XEMU_PC_ADDRESS)
                ftp.pwd()
                break
            except (OSError, EOFError, ftplib.Error):
                if time.monotonic() > deadline:
                    fail("the launcher's FTP server did not answer in xemu")
                time.sleep(2)
        with ftp:
            for path in ("/C/OXOS", "/C/OXOS/extensions", "/C/OXOS/apps"):
                make_folder(ftp, path)
            with open(arguments.debugger, "rb") as data:
                ftp.storbinary("STOR /C/OXOS/extensions/oxos_gdb.xos", data)
            with open(arguments.launcher_xbe, "rb") as data:
                ftp.storbinary("STOR /C/OXOS/apps/oxos_ftp.xbe", data)
            debugger_ini = DEBUGGER_INI.format(wait="yes" if arguments.wait_in else "no",
                                               title_filter=title_filter(arguments.wait_in) if arguments.wait_in else "")
            ftp.storbinary("STOR /C/OXOS/extensions/oxos_gdb.ini", io.BytesIO(debugger_ini.encode()))
            existing = []
            try:
                ftp.retrbinary("RETR /C/OXOS/oxos_extensions.ini", existing.append)
            except ftplib.error_perm:
                pass
            text = b"".join(existing).decode(errors="replace")
            kept, skipping = [], False
            for line in text.replace("\r\n", "\n").split("\n"):
                if line.strip().startswith("["):
                    skipping = line.strip().lower() == "[oxos_gdb]"
                if not skipping and line.strip():
                    kept.append(line)
            ini = "\r\n".join(kept) + ("\r\n" if kept else "") + EXTENSION_SECTION
            ftp.storbinary("STOR /C/OXOS/oxos_extensions.ini", io.BytesIO(ini.encode()))
    finally:
        xemu_stop(arguments)
    say(f"set up {folder}: start it with `xodk xemu start {folder}`")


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


def main():
    parser = argparse.ArgumentParser(prog="xodk", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)

    deploy_parser = commands.add_parser("deploy", help="send a title to the console and start it for the debugger")
    deploy_parser.add_argument("disc")
    deploy_parser.add_argument("--name", required=True, help="the title's folder in the deploy folder")
    deploy_parser.add_argument("--folder", help="the deploy folder, a drive path (default: the console's, else E:\\XODK-DEV)")
    deploy_parser.add_argument("--console", help="the console's debugger, NAME.local or its debug IP")
    deploy_parser.add_argument("--ftp", help="the FTP server, HOST[:PORT], instead of finding it")
    deploy_parser.add_argument("--gdb", help="the debugger, HOST[:PORT] (default: --console, port 2159)")
    deploy_parser.add_argument("--active-address", help="active-mode FTP, the console connecting back to this address")
    deploy_parser.add_argument("--launcher", help="the launcher's XBE on the console (default: XODK Dash, then OXOS's FTP server)")
    deploy_parser.add_argument("--no-wait", action="store_true")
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

    console_parser = commands.add_parser("console", help="the console's launcher: facts, dev builds, launch, delete, reboot")
    console_commands = console_parser.add_subparsers(dest="console_command", required=True)
    for name, run in (("info", console_info), ("launch", console_launch), ("delete", console_delete), ("reboot", console_reboot),
                      ("list", console_list), ("dash", console_dash)):
        sub = console_commands.add_parser(name)
        sub.add_argument("--ftp", required=name not in ("launch", "dash"), help="the launcher's FTP server, HOST[:PORT]")
        if name in ("launch", "dash"):
            sub.add_argument("--console", help="the debugger, HOST[:PORT]: it starts the title when the FTP server does not answer")
        if name == "dash":
            sub.add_argument("--timeout", type=float, default=40, help="seconds for the launchers to come up, together")
        if name == "list":
            sub.add_argument("path", help="a folder on the console (/ for the drives)")
        sub.add_argument("--active-address", help="active-mode FTP, the console connecting back to this address")
        sub.add_argument("--folder", help="the deploy folder, a drive path (default: the console's, else E:\\XODK-DEV)")
        if name in ("launch", "delete"):
            sub.add_argument("name", help="the dev build's folder name" + (", or the path of an XBE or a folder on the console" if name == "launch" else ""))
        sub.set_defaults(run=run)

    xemu_parser = commands.add_parser("xemu", help="xemu for debugging")
    xemu_commands = xemu_parser.add_subparsers(dest="xemu_command", required=True)
    for name, run in (("setup", xemu_setup), ("start", xemu_start), ("stop", xemu_stop), ("settings", xemu_write_settings)):
        sub = xemu_commands.add_parser(name)
        if name == "settings":
            sub.add_argument("settings", help="the title's .vscode/settings.json")
        else:
            sub.add_argument("folder")
        sub.add_argument("--xemu", default=os.environ.get("XODK_XEMU", "xemu"))
        sub.add_argument("--ftp-port", type=int, default=XEMU_FTP_PORT, help="the PC's port forwarded to the FTP server's 21 (0: a free one)")
        sub.add_argument("--gdb-port", type=int, default=XEMU_DEBUGGER_PORT, help="the PC's port forwarded to the debugger's 2159 (0: a free one)")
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
            sub.add_argument("--bios", required=True, help="OXOS's release kernel (bios.bin)")
            sub.add_argument("--debugger", required=True, help="OXOS's oxos_gdb.xos")
            sub.add_argument("--launcher-iso", required=True, help="the launcher (OXOS's FTP server) as a disc image")
            sub.add_argument("--launcher-xbe", required=True, help="the same as an XBE, installed as C:\\OXOS\\apps\\oxos_ftp.xbe")
            sub.add_argument("--base-disk", required=True, help="the hard disk to copy (a qcow2 with a dashboard)")
            sub.add_argument("--wait-in", metavar="DRIVE_PATH",
                             help="every title in this folder waits for gdb at its start (default: none; the deploy tool asks for each)")
        if name == "start":
            sub.add_argument("--iso", help="the disc (default: the launcher)")
            sub.add_argument("--emulator-gdb", type=int, metavar="PORT", help="xemu's own GDB server on PORT (0: a free one), xemu paused at power-on")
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
    arguments.run(arguments)


if __name__ == "__main__":
    main()
