#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors

"""Drives XODK Dash in xemu from the PC, one boot per suite (--suite; several run at once, each on free ports with its
own copy of the disk): main boots an OXOS serial kernel and checks the FTP server (active mode: xemu's nat network
forwards no passive ports), the SITE commands, the UDP 2161 discovery answers, a fixed address set in the IP ADDRESS
tab with the pad and applied, the tabs, deleting a build on the TITLES tab, and that SITE LAUNCH starts an XODK
sample; delete checks only deleting a build; disc checks START with the dash's own disc in the drive (it starts again
from it), disc-empty and disc-plain with an empty drive and a disc that is not an Xbox disc (the dash as the boot
dashboard); subfolders that a title folder's folders without XBEs are read only when
opened, one level at a time; fallback a kernel without the extension list; debugger-on/off/broken the
extension list with oxos_gdb (OXOS's build files, --oxos-artifacts); no-dhcp a network without a DHCP server. The dev
builds and OXOS's files go onto the disk before the boot. Every wait has a timeout.

    python3 -I tests/xodk_dash/run_in_xemu.py DISC.iso --dash-xbe DASH.xbe --launch-xbe SAMPLE.xbe --bios SERIAL_BIOS.bin \\
        --suite delete

xemu runs offscreen (SDL_VIDEODRIVER=offscreen: no window on the desktop) and takes no screenshots (xemu has no QMP
screendump); --window shows the window and grabs the screenshots from it (it needs $DISPLAY; --window-lock takes turns
with other windowed runs). It needs /dev/uinput (the virtual pad), as OXOS's tools/xemu_screenshot.py does, whose
helpers it uses. The sample must print SAMPLE_LINE to the debug output when it starts (input/text_input prints
"text_input:"). Exit status 0 when every check passed."""

import argparse
import fcntl
import ftplib
import io
import os
import pathlib
import random
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import tomllib

OXOS = pathlib.Path(os.environ.get("XODK_TEST_OXOS", pathlib.Path(__file__).resolve().parents[3] / "OXOS"))  # beside XODK, or XODK_TEST_OXOS
sys.path.insert(0, str(OXOS / "tests"))
sys.path.insert(0, str(OXOS / "tools"))
from controller_test import xemu_env  # noqa: E402
from virtual_gamepad import XEMU_PORT1_BINDING, VirtualPad  # noqa: E402
from xemu_screenshot import find_xemu_window, write_files  # noqa: E402

# This run's host ports (free ones, picked at the start, so several runs share the PC) and OXOS's build files.
FTP_HOST_PORT = 0
DISCOVERY_HOST_PORT = 0
GDB_SERIAL_PORT = 0
OXOS_ARTIFACTS = pathlib.Path()
SUITES = ["main", "delete", "subfolders", "disc", "disc-empty", "disc-plain", "fallback", "debugger-on", "debugger-off", "debugger-broken", "no-dhcp"]
HD_720P = 0x00020000
HD_480P = 0x00080000
PAD = {"A": ("A", 1), "B": ("B", 1), "X": ("X", 1), "Y": ("Y", 1), "UP": ("HATY", -1), "DOWN": ("HATY", 1), "LEFT": ("HATX", -1),
       "RIGHT": ("HATX", 1), "LT": ("LT", 255), "RT": ("RT", 255),
       "START": ("START", 1), "BACK": ("BACK", 1)}
# The IPv4 keyboard's keys (src/input/screen_keyboard): row and column of each character, the selection starting on "1".
# "<" is its DEL key: the dash's keyboard has B cancel, so deleting is the key's.
IPV4_KEYS = {"1": (0, 0), "2": (0, 1), "3": (0, 2), "4": (1, 0), "5": (1, 1), "6": (1, 2), "7": (2, 0), "8": (2, 1), "9": (2, 2),
             ".": (3, 0), "0": (3, 1), "<": (3, 2)}

results = []


def free_port(kind=socket.SOCK_STREAM):
    """A port on this PC nothing listens on now."""
    with socket.socket(socket.AF_INET, kind) as probe:
        probe.bind(("127.0.0.1", 0))
        return probe.getsockname()[1]


def check(name, passed, detail=""):
    results.append((name, bool(passed)))
    print(f"{'PASS' if passed else 'FAIL'}  {name}{('  ' + detail) if detail else ''}", flush=True)


class ActiveFtp(ftplib.FTP):
    """ftplib in active mode as xemu's nat network allows it: the console connects to 10.0.2.2, which xemu turns into this
    PC's loopback."""

    def makeport(self):
        listener = socket.create_server(("127.0.0.1", 0))
        listener.settimeout(self.timeout)
        port = listener.getsockname()[1]
        self.sendport("10.0.2.2", port)
        return listener


def connect():
    ftp = ActiveFtp()
    ftp.connect("127.0.0.1", FTP_HOST_PORT, timeout=30)
    ftp.login("xbox", "anything")
    ftp.set_pasv(False)
    return ftp


def make_eeprom(xemu, work, bios, hd):
    """A new EEPROM (xemu writes one when it is missing: started paused until it is there), with HD modes on for 720p
    (the video flags at 0x94, the user section's checksum at 0x60), as OXOS's tools/run.py does."""
    eeprom = work / "eeprom.bin"
    config = work / "init.toml"
    config.write_text(f"[general]\nshow_welcome = false\n\n[sys.files]\nflashrom_path = '{bios}'\neeprom_path = '{eeprom}'\n")
    process = subprocess.Popen([xemu, "-config_path", str(config), "-S"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                               env=dict(os.environ, SDL_VIDEODRIVER="offscreen"))
    try:
        for _ in range(100):
            if eeprom.exists() and eeprom.stat().st_size == 256:
                break
            time.sleep(0.1)
    finally:
        process.terminate()
        process.wait(10)
    if not hd:
        return eeprom
    data = bytearray(eeprom.read_bytes())
    flags = struct.unpack_from("<I", data, 0x94)[0] | HD_720P | HD_480P
    struct.pack_into("<I", data, 0x94, flags)
    struct.pack_into("<I", data, 0x60, 0)
    total = 0
    for offset in range(0x60, 0xC0, 4):
        total += struct.unpack_from("<I", data, offset)[0]
        total = (total & 0xFFFFFFFF) + (total >> 32)
    struct.pack_into("<I", data, 0x60, ~total & 0xFFFFFFFF)
    eeprom.write_bytes(data)
    return eeprom


class Serial:
    """The debug serial port's file, read as it grows."""

    def __init__(self, path):
        self.path = path
        self.seen = 0

    def text(self):
        return self.path.read_text(errors="replace") if self.path.exists() else ""

    def wait_for(self, needle, timeout, after=0):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            text = self.text()
            if needle in text[after:]:
                return True
            time.sleep(0.5)
        return False


def press(pad, button, hold=0.15):
    control, value = PAD[button]
    pad.set(control, value)
    time.sleep(hold)
    pad.set(control, 0)
    time.sleep(0.35)


def type_address(pad, text):
    """Types text on the IPv4 keyboard just opened (its selection on "1"), each character by moving to its key and A."""
    row, column = 0, 0
    for character in text:
        target_row, target_column = IPV4_KEYS[character]
        for _ in range(abs(target_row - row)):
            press(pad, "DOWN" if target_row > row else "UP")
        for _ in range(abs(target_column - column)):
            press(pad, "RIGHT" if target_column > column else "LEFT")
        row, column = target_row, target_column
        press(pad, "A")


# By default xemu runs offscreen (SDL_VIDEODRIVER=offscreen: no window on the PC's desktop, the real GPU all the same)
# and takes no screenshots: xemu 0.8.136 has no QMP screendump. With --window it shows its window, which is grabbed.
capture = {"window": False}


def screenshot(xemu_pid, path):
    if not capture["window"]:
        return False
    window = find_xemu_window(xemu_pid)
    if not window:
        print(f"no xemu window for {path}")
        return False
    subprocess.run(["ffmpeg", "-loglevel", "error", "-y", "-f", "x11grab", "-window_id", window, "-i", os.environ["DISPLAY"], "-frames:v", "1", str(path)],
                   check=True, timeout=60)
    print(f"screenshot {path}")
    return True


def ftp_checks():
    ftp = connect()
    check("login and greeting", "XODK Dash" in ftp.getwelcome(), ftp.getwelcome())
    features = ftp.sendcmd("FEAT")
    check("FEAT lists MLST and REST STREAM", "MLST type*;size*;modify*;" in features and "REST STREAM" in features)
    check("PWD at the root", ftp.pwd() == "/")
    root = []
    ftp.retrlines("LIST", root.append)
    check("LIST / shows the drives", any(line.endswith(" E") for line in root) and any(line.endswith(" C") for line in root), " | ".join(root))
    pasv = ftp.sendcmd("PASV")
    check("PASV answers 227", pasv.startswith("227"), pasv)
    ftp.set_pasv(False)

    for folder in ("/E/XODK-DEV", "/E/XODK-DEV/text_input", "/E/XODK-DEV/xodk_dash", "/E/xodk_dash_test"):
        try:
            ftp.mkd(folder)
        except ftplib.error_perm:
            pass
    check("CWD into a new folder", ftp.cwd("/E/xodk_dash_test").startswith("250"))
    check("CWD to a drive path", ftp.cwd("E:\\xodk_dash_test").startswith("250") and ftp.pwd() == "/E/xodk_dash_test", ftp.pwd())
    made = ftp.mkd("sub")
    check("MKD and RMD", made == "/E/xodk_dash_test/sub" and ftp.rmd("sub").startswith("250"), made)

    data = random.Random(7).randbytes(3 * 1024 * 1024 + 12345)
    ftp.storbinary("STOR blob.bin", io.BytesIO(data))
    check("SIZE after STOR", ftp.size("blob.bin") == len(data))
    back = io.BytesIO()
    ftp.retrbinary("RETR blob.bin", back.write)
    check("RETR gives the bytes stored", back.getvalue() == data)
    tail = io.BytesIO()
    ftp.retrbinary("RETR blob.bin", tail.write, rest=1_000_000)
    check("RETR with REST", tail.getvalue() == data[1_000_000:])
    ftp.storbinary("STOR half.bin", io.BytesIO(data[:1_500_000]))
    ftp.storbinary("STOR half.bin", io.BytesIO(data[1_500_000:]), rest=1_500_000)
    whole = io.BytesIO()
    ftp.retrbinary("RETR half.bin", whole.write)
    check("STOR with REST", whole.getvalue() == data)
    ftp.storbinary("APPE half.bin", io.BytesIO(b"tail"))
    check("APPE", ftp.size("half.bin") == len(data) + 4)
    mdtm = ftp.sendcmd("MDTM blob.bin")
    check("MDTM", mdtm.startswith("213 ") and len(mdtm) == 18, mdtm)
    listing = []
    ftp.retrlines("LIST", listing.append)
    blob = [line for line in listing if line.endswith(" blob.bin")]
    check("LIST line format", blob and blob[0].startswith("-rw-rw-rw- 1 xbox xbox ") and str(len(data)) in blob[0], blob[0] if blob else "")
    check("LIST shows a time of day for a new file", blob and blob[0].split()[7].count(":") == 1, blob[0] if blob else "")
    facts = []
    ftp.retrlines("MLSD", facts.append)
    check("MLSD facts", any(line.startswith(f"type=file;size={len(data)};modify=") and line.endswith(" blob.bin") for line in facts), " | ".join(facts))
    mlst = ftp.sendcmd("MLST blob.bin")
    check("MLST", "type=file;size=" in mlst and "/E/xodk_dash_test/blob.bin" in mlst, mlst.replace("\n", " | "))
    ftp.rename("blob.bin", "renamed.bin")
    check("RNFR and RNTO", ftp.size("renamed.bin") == len(data))
    try:
        ftp.rename("renamed.bin", "/C/xodk_dash_moved.bin")
        moved = ftp.size("/C/xodk_dash_moved.bin") == len(data)
        ftp.delete("/C/xodk_dash_moved.bin")
    except ftplib.Error as error:
        moved = False
        print(f"cross-drive move: {error}")
    check("RNTO to another drive (copy and delete)", moved)
    ftp.delete("half.bin")
    try:
        ftp.size("half.bin")
        deleted = False
    except ftplib.error_perm:
        deleted = True
    check("DELE", deleted)
    ftp.cwd("/E")
    check("RMD of the test folder", ftp.rmd("/E/xodk_dash_test").startswith("250"))

    info = ftp.sendcmd("SITE INFO")
    facts = dict(item.split("=", 1) for item in info[4:].split(";") if "=" in item)
    check("SITE INFO", info.startswith("200 ") and facts.get("dash") == "xodk_dash" and facts.get("console") == "" and facts.get("dev_folder") == "E:\\XODK-DEV"
          and facts.get("dev_folder_ftp") == "/E/XODK-DEV", info)
    listing = ftp.sendcmd("SITE EXTENSIONS")
    check("SITE EXTENSIONS lists the extensions", listing.startswith("200-Extensions") and listing.rstrip().endswith("200 End"), listing.replace("\r\n", " | "))
    refused = None
    try:
        ftp.sendcmd("SITE EXTENSION no_such_extension ON")
    except ftplib.error_perm as error:
        refused = str(error)
    check("SITE EXTENSION refuses an extension that is not installed", refused is not None and refused.startswith("550"), refused)
    unknown = None
    try:
        ftp.sendcmd("SITE NOSUCH")
    except ftplib.error_perm as error:
        unknown = str(error)
    check("unknown SITE command answers 504", unknown is not None and unknown.startswith("504"), unknown or "")
    try:
        ftp.sendcmd("SITE FORMAT-EXFAT")
        format_answer = "200"
    except ftplib.Error as error:
        format_answer = str(error)
    check("SITE FORMAT-EXFAT without YES erases nothing", format_answer.startswith("200") or format_answer.startswith("502"), format_answer)

    ftp.quit()
    return facts


def fallback_checks():
    """On a kernel without the extension list the files on C: decide: the debugger turned on is installed and names
    the console; turned off, it is disabled."""
    ftp = connect()
    for folder in ("/C/OXOS", "/C/OXOS/extensions"):
        try:
            ftp.mkd(folder)
        except ftplib.error_perm:
            pass
    ftp.storbinary("STOR /C/OXOS/extensions/oxos_gdb.ini", io.BytesIO(b"transport = serial\r\nname = test-dash\r\nport = 2159\r\n"))
    ftp.storbinary("STOR /C/OXOS/extensions/oxos_gdb.xos", io.BytesIO(b"only its being there counts\r\n"))
    ftp.storbinary("STOR /C/OXOS/oxos_extensions.ini", io.BytesIO(b"; on\r\n[ OXOS_GDB ]\r\nextension = oxos_gdb.xos\r\n  Enabled = YES ; on\r\n"))
    time.sleep(6)
    named = ftp.sendcmd("SITE INFO")
    check("without the extension list, turned on: installed, the console named after the debugger", ";console=test-dash.local;" in named
          and ";debugger=installed;" in named, named)
    ftp.storbinary("STOR /C/OXOS/oxos_extensions.ini", io.BytesIO(b"[oxos_gdb]\r\nextension = oxos_gdb.xos\r\nenabled = no\r\n"))
    time.sleep(6)
    disabled = ftp.sendcmd("SITE INFO")
    check("turned off: disabled, no console name", ";console=;" in disabled and ";debugger=disabled;" in disabled, disabled)
    ftp.quit()


def discovery_checks():
    for question, prefix in ((b"OXOS?", "oxos_ftp "), (b"XODK?", "xodk_dash ")):
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
            udp.settimeout(5)
            answer = b""
            for _ in range(3):
                udp.sendto(question, ("127.0.0.1", DISCOVERY_HOST_PORT))
                try:
                    answer = udp.recv(512)
                    break
                except socket.timeout:
                    continue
        text = answer.decode(errors="replace")
        if question == b"OXOS?":
            parts = text.split()
            check("UDP 2161 OXOS? answer", len(parts) == 3 and parts[0] == "oxos_ftp" and parts[1].count(":") == 5 and parts[2] == "10.0.2.15", text)
        else:
            check("UDP 2161 XODK? answer", text.startswith(prefix) and "dev_folder=E:\\XODK-DEV" in text, text)


def site_info():
    """SITE INFO's facts, from a new FTP connection."""
    ftp = connect()
    info = ftp.sendcmd("SITE INFO")
    ftp.quit()
    return dict(item.split("=", 1) for item in info[4:].split(";") if "=" in item)


def titles_checks():
    """SITE TITLES lists the title folders (the shipped xodk_dash.ini: E:\\XODK-DEV, the deploy folder) and their titles;
    SITE DEPLOY-FOLDER refuses a folder that is not a title folder."""
    ftp = connect()
    try:
        answer = ftp.sendcmd("SITE TITLES")
        lines = [line.strip().split("\t") for line in answer.splitlines()[1:-1]]
        check("SITE TITLES names the deploy folder", ["folder", "E:\\XODK-DEV", "deploy"] in lines, answer)
        titles = [fields[2] for fields in lines if fields[0] == "title"]
        check("SITE TITLES lists the dev builds' XBEs", "E:\\XODK-DEV\\text_input\\default.xbe" in titles, answer)
        for folder in ("/E/not-a-title-folder", "/Q/no-such-drive"):
            try:
                refused = ftp.sendcmd(f"SITE DEPLOY-FOLDER {folder}")
            except ftplib.error_perm as error:
                refused = str(error)
            check(f"SITE DEPLOY-FOLDER refuses {folder}", refused[:1] == "5", refused)
        check("one answer for each command: SITE INFO answers after them", ftp.sendcmd("SITE INFO").startswith("200 dash=xodk_dash"))
    finally:
        ftp.quit()


def wait_for_ftp(timeout):
    """Waits until the dash's FTP server answers (a release kernel logs nothing on the serial port); False at timeout."""
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        try:
            connect().quit()
            return True
        except (OSError, EOFError, ftplib.Error):  # EOFError: a server going down as the dash starts again
            time.sleep(2)
    return False


class Gdb:
    """gdb's remote serial protocol, enough to attach, resume and detach, over xemu's serial port as a TCP server."""

    def __init__(self, port):
        self.socket = socket.create_connection(("127.0.0.1", port), timeout=15)
        self.buffer = b""

    def send(self, data):
        checksum = sum(data.encode()) % 256
        self.socket.sendall(f"${data}#{checksum:02x}".encode())

    def receive(self):
        """The next answer's data (acknowledged), skipping acknowledgements, console output and anything outside packets."""
        while True:
            start = self.buffer.find(b"$")
            end = self.buffer.find(b"#", start + 1) if start >= 0 else -1
            if start >= 0 and end >= 0 and len(self.buffer) >= end + 3:
                data = self.buffer[start + 1:end].decode(errors="replace")
                self.buffer = self.buffer[end + 3:]
                self.socket.sendall(b"+")
                # Console output (O packets: the title's debug text while gdb is attached) is not an answer.
                if data.startswith("O") and data != "OK":
                    continue
                return data
            chunk = self.socket.recv(4096)
            if not chunk:
                raise ConnectionError("the console closed gdb's connection")
            self.buffer += chunk

    def close(self):
        self.socket.close()


def debugger_checks(xemu_pid, pad, shots, mode):
    """The extension list (exports 440 and 441) through the dash, with oxos_gdb.xos on C:: turned off, disabled; turned
    on but not a loadable extension (broken), failed; turned on, installed (LOADED), then connected while gdb is
    attached and installed again after it detaches. The disk also holds a section naming a missing file (FAILED,
    NOT_READ) and an .xos no section names (INSTALLED only), for the EXTENSIONS tab."""
    shoot = (lambda name: screenshot(xemu_pid, shots / name)) if shots else (lambda name: None)
    up = wait_for_ftp(180)
    check("the dash answers FTP on OXOS", up)
    if not up:
        return
    time.sleep(6)
    facts = site_info()

    def show_extensions(name):
        press(pad, "RT")
        press(pad, "RT")
        time.sleep(1.5)
        shoot(name)
        press(pad, "LT")
        press(pad, "LT")

    if mode == "off":
        check("turned off: debugger=disabled, no console name", facts.get("debugger") == "disabled" and facts.get("console") == "", str(facts))
        shoot("11_debugger_disabled.png")
        show_extensions("11_extensions_disabled.png")
        debugger_address_checks(pad, shoot)
        switch_extension_checks(pad, shoot)
        return
    if mode == "broken":
        check("turned on, not an extension: debugger=failed", facts.get("debugger") == "failed", str(facts))
        shoot("14_debugger_failed.png")
        show_extensions("14_extensions_failed.png")
        return
    check("LOADED, no gdb: debugger=installed, the console named after it", facts.get("debugger") == "installed"
          and facts.get("console") == "test-dash.local", str(facts))
    shoot("12_no_debugger_connected.png")
    show_extensions("12_extensions_loaded.png")
    gdb = Gdb(GDB_SERIAL_PORT)
    try:
        gdb.send("?")
        stop = gdb.receive()
        check("gdb attaches over the serial port", stop.startswith("S") or stop.startswith("T"), stop)
        gdb.send("c")
        time.sleep(3)
        state = site_info().get("debugger")
        check("ATTACHED with gdb attached: debugger=connected", state == "connected", f"debugger={state}")
        time.sleep(1)
        shoot("13_gdb_connected.png")
        show_extensions("13_extensions_gdb_connected.png")
        gdb.socket.sendall(b"\x03")
        gdb.receive()
        gdb.send("D")
        check("gdb detaches", gdb.receive() == "OK")
    finally:
        gdb.close()
    time.sleep(3)
    check("after the detach: debugger=installed", site_info().get("debugger") == "installed")


def read_console_file(path):
    """A file's text over FTP (PATH as /C/OXOS/...), or None when it cannot be read."""
    ftp = connect()
    data = io.BytesIO()
    try:
        ftp.retrbinary(f"RETR {path}", data.write)
        return data.getvalue().decode(errors="replace")
    except ftplib.error_perm:
        return None
    finally:
        ftp.quit()


def debugger_address_checks(pad, shoot):
    """IP ADDRESS's debugger section (oxos_gdb installed): STATIC, 10.0.2.250 typed on the IPv4 keyboard, applied without starting
    the dash again; oxos_gdb.ini gets static_ip and keeps its other lines."""
    before = read_console_file("/C/OXOS/extensions/oxos_gdb.ini")
    press(pad, "RT")
    time.sleep(1)
    press(pad, "DOWN")  # the console is on DHCP: its addresses are skipped, to the debugger's mode
    press(pad, "RIGHT")
    press(pad, "A")  # STATIC
    press(pad, "DOWN")
    press(pad, "A")  # type the address on the IPv4 keyboard: 0.0.0.0 deleted with DEL, 10.0.2.250 typed, START enters it
    type_address(pad, "<" * len("0.0.0.0") + "10.0.2.250")
    press(pad, "START")
    time.sleep(0.5)
    shoot("15_debugger_address.png")
    press(pad, "DOWN")
    press(pad, "A")  # APPLY: it asks whether to start the dash again
    time.sleep(1)
    shoot("16_debugger_restart_question.png")
    press(pad, "B")  # not now
    time.sleep(1)
    after = read_console_file("/C/OXOS/extensions/oxos_gdb.ini")
    expected = before.replace("wait_for_gdb = no\r\n", "wait_for_gdb = no\r\nstatic_ip = 10.0.2.250\r\n") if before else None
    check("the debugger's static address goes into oxos_gdb.ini, other lines kept", after is not None and after == expected, repr(after))
    check("saving only the debugger's address leaves the console's network running", site_info().get("ip") == "10.0.2.15")
    press(pad, "LT")
    time.sleep(1)


def switch_extension_checks(pad, shoot):
    """EXTENSIONS: ON picked for oxos_gdb (disabled, the third in the kernel's list, as oxos_extensions.ini orders it),
    then APPLY under the list and A to the restart question enable it in oxos_extensions.ini (every other line kept) and
    the dash starts again with the debugger loaded."""
    before = read_console_file("/C/OXOS/oxos_extensions.ini")
    press(pad, "RT")
    press(pad, "RT")
    time.sleep(1)
    press(pad, "DOWN")
    press(pad, "DOWN")
    press(pad, "LEFT")
    press(pad, "A")  # ON
    for _ in range(6):  # past the list to the buttons, APPLY highlighted
        press(pad, "DOWN")
    time.sleep(1)
    shoot("17_extension_pending.png")
    press(pad, "A")  # APPLY: it asks before the dash starts again
    time.sleep(1)
    shoot("17_extension_restart_question.png")
    press(pad, "A")
    time.sleep(3)
    up = wait_for_ftp(180)
    check("after enabling, the dash starts again", up)
    if not up:
        return
    after = read_console_file("/C/OXOS/oxos_extensions.ini")
    head, _, rest = (before or "").partition("[oxos_gdb]")
    expected = head + "[oxos_gdb]" + rest.replace("enabled = no", "enabled = yes", 1)
    check("ON, APPLY: oxos_gdb enabled in oxos_extensions.ini, other lines kept", before is not None and after == expected, repr(after))
    time.sleep(6)
    facts = site_info()
    check("after the restart the debugger is loaded: debugger=installed", facts.get("debugger") == "installed", str(facts))
    shoot("18_debugger_enabled.png")


def build_exists(name):
    """Whether /E/XODK-DEV/NAME/default.xbe is there, over FTP."""
    ftp = connect()
    try:
        ftp.size(f"/E/XODK-DEV/{name}/default.xbe")
        return True
    except ftplib.error_perm:
        return False
    finally:
        ftp.quit()


def delete_checks(pad, serial, shoot, dash_xbe):
    """Deleting a build on the TITLES tab: B asks, B again keeps it, B then A deletes its whole folder (subfolders too);
    A asks before a launch (B: none).
    Then the dash is started from its own dev folder, where B only says why it cannot delete itself. The builds on the
    disk were put there before the boot; the one to delete is uploaded now, and is first in the list by name."""
    ftp = connect()
    for folder in ("/E/XODK-DEV/delete_me", "/E/XODK-DEV/delete_me/data"):
        try:
            ftp.mkd(folder)
        except ftplib.error_perm:
            pass
    ftp.storbinary("STOR /E/XODK-DEV/delete_me/default.xbe", io.BytesIO(b"a build to delete\r\n" * 16))
    ftp.storbinary("STOR /E/XODK-DEV/delete_me/data/level.bin", io.BytesIO(b"level" * 1000))
    ftp.quit()
    time.sleep(4)  # the list is read again after the files stop changing
    # The tree opens on the deploy folder (selected): its first folder, by name, is delete_me.
    press(pad, "UP")
    press(pad, "DOWN")
    press(pad, "B")
    time.sleep(1)
    shoot("21_confirm_delete.png")
    press(pad, "B")
    time.sleep(1)
    check("B, B: the build stays", build_exists("delete_me"))
    mark = len(serial.text())
    press(pad, "B")
    press(pad, "A")
    deleted = serial.wait_for("ftp: deleted E:\\XODK-DEV\\delete_me", 20, after=mark)
    check("B, A: the dash logs the delete", deleted)
    check("B, A: the build's folder is gone", not build_exists("delete_me"))
    time.sleep(1)
    shoot("22_after_delete.png")
    # A asks before a launch; B keeps the dash running. The deleted build's folder is gone: its title folder is selected.
    mark = len(serial.text())
    press(pad, "DOWN")   # text_input (the builds are listed by name)
    press(pad, "DOWN")   # xodk_dash
    press(pad, "RIGHT")  # opens the dash's own folder
    press(pad, "DOWN")   # its default.xbe
    time.sleep(1)
    shoot("24_titles_tree.png")
    press(pad, "A")
    time.sleep(1)
    shoot("25_launch_question.png")
    press(pad, "B")
    time.sleep(2)
    check("A asks before a launch; B starts nothing", "starting " not in serial.text()[mark:] and site_info().get("dash") == "xodk_dash")

    # The dash started from E:\XODK-DEV\xodk_dash: B on its folder says it runs from there, A deletes nothing.
    mark = len(serial.text())
    ftp = connect()
    with open(dash_xbe, "rb") as file:
        ftp.storbinary("STOR /E/XODK-DEV/xodk_dash/default.xbe", file)
    ftp.sendcmd("SITE LAUNCH /E/XODK-DEV/xodk_dash")
    ftp.close()
    restarted = serial.wait_for("ftp: ftp://", 120, after=mark)
    check("the dash starts again from its dev folder", restarted)
    if not restarted:
        return
    time.sleep(4)
    press(pad, "DOWN")  # text_input
    press(pad, "DOWN")  # xodk_dash
    press(pad, "B")
    time.sleep(1)
    shoot("23_refused.png")
    press(pad, "A")
    time.sleep(1)
    press(pad, "B")
    check("its own folder is not deleted", build_exists("xodk_dash"))


# The subfolders suite's title folder: Library holds Puzzle and Racing, which hold titles' folders.
SUBFOLDER_TITLES = ["E:\\Library\\Puzzle\\Blocks\\default.xbe", "E:\\Library\\Racing\\Kart\\default.xbe"]
SUBFOLDER_SETTINGS = "title_folder1 = E:\\XODK-DEV\r\ntitle_folder2 = E:\\Library\r\ntitle_folder3 = E:\\\r\ndeploy_folder = title_folder1\r\n"


def listed_titles():
    """The XBEs SITE TITLES lists, and its title folders."""
    ftp = connect()
    try:
        answer = ftp.sendcmd("SITE TITLES")
    finally:
        ftp.quit()
    lines = [line.strip().split("\t") for line in answer.splitlines()[1:-1]]
    return [fields[2] for fields in lines if fields[0] == "title"], [fields[1] for fields in lines if fields[0] == "folder"]


def subfolder_checks(pad, serial, shoot):
    """A title folder (E:\\Library) whose folders hold no XBE of their own: they show as subfolders, and what is in one
    is read only when it is opened. E:\\ itself is a title folder too. The dash runs from E:\\XODK-DEV\\xodk_dash, beside
    the xodk_dash.ini that names them."""
    mark = len(serial.text())
    ftp = connect()
    ftp.sendcmd("SITE LAUNCH /E/XODK-DEV/xodk_dash")
    ftp.close()
    restarted = serial.wait_for("ftp: ftp://", 120, after=mark)
    check("the dash starts from its dev folder with the subfolders' settings", restarted)
    if not restarted:
        return
    time.sleep(4)
    titles, folders = listed_titles()
    check("SITE TITLES names E:\\Library and the drive's top folder", "E:\\Library" in folders and "E:" in folders, str(folders))
    check("nothing under a subfolder is read before it opens", not any(title in titles for title in SUBFOLDER_TITLES), str(titles))
    # E:\\XODK-DEV is both a title folder and a subfolder of E:\\; open as the first only, it is read once.
    check("a title folder inside another is not read twice", titles.count("E:\\XODK-DEV\\xodk_dash\\default.xbe") == 1, str(titles))
    # The tree: E:\\XODK-DEV open (its xodk_dash), E:\\Library, E:. Close the first, open E:\\Library (Puzzle, Racing).
    press(pad, "UP")
    press(pad, "LEFT")
    press(pad, "DOWN")
    press(pad, "RIGHT")
    time.sleep(1)
    titles, _ = listed_titles()
    check("opening the title folder reads no subfolder", not any(title in titles for title in SUBFOLDER_TITLES), str(titles))
    press(pad, "RIGHT")  # into it: Puzzle
    press(pad, "DOWN")   # Racing
    press(pad, "RIGHT")  # opens Racing: Kart
    time.sleep(1)
    shoot("31_subfolder_open.png")
    titles, _ = listed_titles()
    check("opening Racing reads it, and only it", SUBFOLDER_TITLES[1] in titles and SUBFOLDER_TITLES[0] not in titles, str(titles))
    # Files changing make the dash read the list again: the open subfolder is read again with it.
    ftp = connect()
    ftp.storbinary("STOR /E/XODK-DEV/changed.txt", io.BytesIO(b"changed\r\n"))
    ftp.quit()
    time.sleep(5)
    titles, _ = listed_titles()
    check("a list read again keeps the open subfolder's titles", SUBFOLDER_TITLES[1] in titles and SUBFOLDER_TITLES[0] not in titles, str(titles))
    press(pad, "DOWN")   # Kart
    press(pad, "RIGHT")  # opens it: its default.xbe
    press(pad, "DOWN")
    mark = len(serial.text())
    press(pad, "A")
    time.sleep(1)
    shoot("32_subfolder_launch.png")
    press(pad, "B")
    time.sleep(1)
    check("A on a title in a subfolder asks before its launch", "starting " not in serial.text()[mark:] and site_info().get("dash") == "xodk_dash")


def big_upload():
    """A large upload with ALLO, sent at about 5 MB/s so it is still on screen for a while; returns when it is done."""
    ftp = connect()
    size = 96 * 1024 * 1024
    ftp.sendcmd(f"ALLO {size}")
    block = random.Random(1).randbytes(1024 * 1024)

    class Source(io.RawIOBase):
        def __init__(self):
            self.left = size

        def readable(self):
            return True

        def readinto(self, buffer):
            count = min(len(buffer), self.left, len(block))
            time.sleep(count / (5 * 1024 * 1024))
            buffer[:count] = block[:count]
            self.left -= count
            return count

    ftp.storbinary("STOR /E/big_upload.bin", io.BufferedReader(Source(), 1024 * 1024), blocksize=256 * 1024)
    ftp.delete("/E/big_upload.bin")
    ftp.quit()


def disk_files(suite, arguments, work):
    """What the suite puts on the disk before the boot, as write_files takes it (LOCAL=X:\\PATH)."""
    if suite == "main":
        return [f"{arguments.launch_xbe}=E:\\XODK-DEV\\text_input\\default.xbe", f"{arguments.dash_xbe}=E:\\XODK-DEV\\xodk_dash\\default.xbe"]
    if suite == "delete":
        return [f"{arguments.dash_xbe}=E:\\XODK-DEV\\xodk_dash\\default.xbe"]
    if suite == "subfolders":
        settings = work / "xodk_dash.ini"
        settings.write_text(SUBFOLDER_SETTINGS, newline="")
        return [f"{arguments.dash_xbe}=E:\\XODK-DEV\\xodk_dash\\default.xbe", f"{settings}=E:\\XODK-DEV\\xodk_dash\\xodk_dash.ini"] + \
            [f"{arguments.launch_xbe}={title}" for title in SUBFOLDER_TITLES]
    if suite in ("disc-empty", "disc-plain"):
        settings = work / "oxos_settings.ini"
        settings.write_text(BOOT_DASHBOARD_SETTINGS, newline="")
        return [f"{arguments.dash_xbe}=C:\\OXOS\\apps\\xodk_dash.xbe", f"{settings}=C:\\OXOS\\oxos_settings.ini"]
    if not suite.startswith("debugger-"):
        return []
    # The shipped oxos_extensions.ini (its oxos_igs section names a file this disk does not have: FAILED, NOT_READ),
    # oxos_gdb turned on or off, a section naming a missing file, and an .xos no section names.
    enabled = "no" if suite == "debugger-off" else "yes"
    shipped = (OXOS_ARTIFACTS / "oxos_extensions.ini").read_text()
    head, _, rest = shipped.partition("[oxos_gdb]")
    rest = rest.replace("enabled = no", f"enabled = {enabled}", 1)
    extensions = work / "oxos_extensions.ini"
    extensions.write_text(head + "[oxos_gdb]" + rest + "\r\n[missing]\r\nextension = missing.xos\r\nenabled = yes\r\n")
    settings = work / "oxos_gdb.ini"
    settings.write_text("name = test-dash.local\r\ntransport = serial\r\nport = 2159\r\nwait_for_gdb = no\r\n")
    extension = OXOS_ARTIFACTS / "oxos_gdb.xos"
    if suite == "debugger-broken":
        extension = work / "broken.xos"
        extension.write_bytes(b"not an extension\r\n" * 64)
    unlisted = work / "unlisted.xos"
    unlisted.write_bytes(b"an extension no section names\r\n" * 8)
    return [f"{extensions}=C:\\OXOS\\oxos_extensions.ini", f"{extension}=C:\\OXOS\\extensions\\oxos_gdb.xos",
            f"{settings}=C:\\OXOS\\extensions\\oxos_gdb.ini", f"{unlisted}=C:\\OXOS\\extensions\\unlisted.xos"]


# The disc-empty and disc-plain suites start the dash as OXOS's boot dashboard, with no title disc in the drive.
BOOT_DASHBOARD_SETTINGS = "[dashboard]\r\ndashboard_1 = C:\\OXOS\\apps\\xodk_dash.xbe\r\n\r\n[boot_video]\r\nboot_video_enabled = no\r\n"


def make_plain_disc(work):
    """A disc image with a file on it and no Xbox file system: what an audio CD or a PC disc is to the kernel."""
    folder = work / "plain_disc"
    folder.mkdir()
    (folder / "readme.txt").write_text("a disc that is not an Xbox disc\n")
    image = work / "plain.iso"
    subprocess.run(["xorrisofs", "-quiet", "-o", str(image), str(folder)], check=True, timeout=60)
    return image


def disc_checks(pad, serial, shoot, suite):
    """START with the dash's own disc in the drive (disc: a title disc, the dash starts again from it), with the drive
    empty (disc-empty) or with a disc that is no Xbox disc (disc-plain): the dash finds what is in the drive by itself,
    and START does something only with a title disc."""
    expected = {"disc": "ftp: Disc: title disc", "disc-empty": "ftp: Disc: no disc"}.get(suite, "ftp: Disc: unknown disc")
    found = serial.wait_for(expected, 60)
    check(f"the dash finds {expected.removeprefix('ftp: Disc: ')}", found, "" if found else serial.text()[-300:])
    mark = len(serial.text())
    press(pad, "START")
    if suite == "disc":
        check("START finds the title on the disc", serial.wait_for("ftp: START: title disc", 60, after=mark))
        restarted = serial.wait_for("ftp: ftp://", 180, after=mark) and "ftp: XODK Dash" in serial.text()[mark:]
        check("START starts the disc's title (the dash again)", restarted)
        return
    time.sleep(3)
    shoot("02_no_disc_hint.png")
    check("START does nothing", "ftp: START:" not in serial.text()[mark:], serial.text()[mark:][-300:])
    check("the dash stays", "ftp: XODK Dash" not in serial.text()[mark:])


def main_checks(xemu_pid, pad, serial, shoot, arguments):
    """Everything one boot can check: FTP, discovery, an upload on screen, the address editor, the tabs, deleting a
    build, and SITE LAUNCH of a sample."""
    ftp_checks()
    discovery_checks()
    titles_checks()
    upload = threading.Thread(target=big_upload)
    upload.start()
    time.sleep(8)
    shoot("02_upload.png")
    upload.join(300)
    check("a 96 MB upload with ALLO", not upload.is_alive())
    time.sleep(4)  # the lists are read again after the files stop changing
    shoot("03_titles.png")
    # IP ADDRESS: STATIC, an address edited and cancelled, then the current addresses applied.
    press(pad, "RT")
    time.sleep(1)
    shoot("04_address_info.png")
    press(pad, "RIGHT")
    press(pad, "A")
    time.sleep(0.5)
    shoot("05_address_static.png")
    press(pad, "DOWN")
    press(pad, "A")
    type_address(pad, "<9")  # DEL leaves 10.0.2.1 in the box, then 10.0.2.19
    time.sleep(0.5)
    shoot("06_ip_editor.png")
    press(pad, "B")  # cancelled: the address stays 10.0.2.15 and the keyboard closes
    press(pad, "A")
    type_address(pad, "<<7")
    press(pad, "BACK")  # cancelled again, with BACK
    # With the keyboard closed, five rows down is the buttons' row and A applies; left open, the presses would type.
    for _ in range(5):
        press(pad, "DOWN")
    mark = len(serial.text())
    press(pad, "A")
    saved = serial.wait_for("ftp: network settings saved: static 10.0.2.15, mask 255.255.255.0, gateway 10.0.2.2", 20, after=mark)
    check("B and BACK cancel an address being typed: the keyboard closes and the address stays 10.0.2.15", saved)
    restarted = serial.wait_for("ftp: ftp://10.0.2.15/ (fixed address", 60, after=mark)
    check("the network starts again with the fixed address", restarted)
    time.sleep(2)
    shoot("07_address_saved.png")
    check("FTP answers after the network restart", site_info().get("ip") == "10.0.2.15")
    for name in ("08_extensions.png", "09_activity_log.png", "10_exit.png", None):
        press(pad, "RT")
        time.sleep(1)
        if name:
            shoot(name)
    delete_checks(pad, serial, shoot, arguments.dash_xbe)
    mark = len(serial.text())
    ftp = connect()
    answer = ftp.sendcmd("SITE LAUNCH /E/XODK-DEV/text_input")
    check("SITE LAUNCH answers 200", answer.startswith("200 Launching /E/XODK-DEV/text_input/default.xbe"), answer)
    started = serial.wait_for(arguments.sample_line, 90, after=mark)
    check("SITE LAUNCH starts the sample", started)


def run_suite(suite, arguments):
    """One boot of xemu and the suite's checks; the exit status: 0 when every check passed."""
    global FTP_HOST_PORT, DISCOVERY_HOST_PORT, GDB_SERIAL_PORT
    FTP_HOST_PORT = free_port()
    DISCOVERY_HOST_PORT = free_port(socket.SOCK_DGRAM)
    GDB_SERIAL_PORT = free_port()
    silent_ports = (free_port(socket.SOCK_DGRAM), free_port(socket.SOCK_DGRAM))
    bios = {"fallback": arguments.bios_without_list, "debugger-on": OXOS_ARTIFACTS / "bios.bin", "debugger-off": OXOS_ARTIFACTS / "bios.bin",
            "debugger-broken": OXOS_ARTIFACTS / "bios.bin"}.get(suite, arguments.bios)
    if not bios or not pathlib.Path(bios).exists():
        sys.exit(f"{suite}: no BIOS for it ({bios}): see --bios, --bios-without-list and --oxos-artifacts")
    sd = arguments.sd or suite == "fallback"  # the fallback suite looks at 480p, the others at 720p
    work = pathlib.Path(tempfile.mkdtemp(prefix=f"xodk-dash-{suite}-"))
    hdd = work / "hdd.qcow2"
    shutil.copyfile(arguments.hdd, hdd)
    files = disk_files(suite, arguments, work)
    if files:
        write_files(str(hdd), files)
    eeprom = make_eeprom(arguments.xemu, work, bios, not sd)
    serial_path = work / "serial.log"
    shots = pathlib.Path(arguments.shots) / suite if arguments.shots else None
    if shots:
        shots.mkdir(parents=True, exist_ok=True)
    network = ("\n[net]\nenable = true\nbackend = 'udp'\n[net.udp]\n"
               f"bind_addr = '127.0.0.1:{silent_ports[0]}'\nremote_addr = '127.0.0.1:{silent_ports[1]}'\n" if suite == "no-dhcp" else
               "\n[net]\nenable = true\nbackend = 'nat'\n[net.nat]\nforward_ports = ["
               f"{{host = {FTP_HOST_PORT}, guest = 21, protocol = 'tcp'}}, {{host = {DISCOVERY_HOST_PORT}, guest = 2161, protocol = 'udp'}}]\n")
    disc = {"disc-empty": "", "disc-plain": make_plain_disc(work) if suite == "disc-plain" else ""}.get(suite, os.path.abspath(arguments.iso))
    config = work / "xemu.toml"
    config.write_text(
        "[general]\nshow_welcome = false\nskip_boot_anim = true\n\n"
        + f"[display.window]\nvsync = false\nstartup_size = '{'640x480' if sd else '1280x720'}'\n\n"
        + ("" if sd else "[sys]\navpack = 'hdtv'\n\n")
        + f"[sys.files]\nflashrom_path = '{bios}'\neeprom_path = '{eeprom}'\nhdd_path = '{hdd}'\ndvd_path = '{disc}'\n"
        + XEMU_PORT1_BINDING + network)
    # A config xemu cannot parse would stop it at an error dialog: check it first.
    try:
        with open(config, "rb") as file:
            tomllib.load(file)
    except tomllib.TOMLDecodeError as error:
        shutil.rmtree(work, ignore_errors=True)
        sys.exit(f"the generated xemu config does not parse: {error}")
    pad = VirtualPad()
    serial_target = f"tcp:127.0.0.1:{GDB_SERIAL_PORT},server,nowait" if suite == "debugger-on" else f"file:{serial_path}"
    capture["window"] = arguments.window
    # OXOS's environment for test xemus: SDL's offscreen video driver unless a window is asked for.
    xemu = subprocess.Popen([arguments.xemu, "-config_path", str(config), "-device", "lpc47m157", "-serial", serial_target] + arguments.xemu_arg,
                            stdout=open(work / "xemu.log", "w"), stderr=subprocess.STDOUT, env=xemu_env(window=arguments.window), start_new_session=True)
    print(f"{suite}: xemu pid {xemu.pid}, work folder {work}, FTP on {FTP_HOST_PORT}", flush=True)
    watchdog = threading.Timer(arguments.timeout, lambda: os.kill(xemu.pid, signal.SIGKILL))
    watchdog.start()
    serial = Serial(serial_path)
    shoot = (lambda name: screenshot(xemu.pid, shots / name)) if shots else (lambda name: None)
    try:
        if suite.startswith("debugger-"):
            debugger_checks(xemu.pid, pad, shots, suite.removeprefix("debugger-"))
        elif suite == "no-dhcp":
            failed = serial.wait_for("ftp: network: ", 120)
            check("without a DHCP server the dash says so and retries", failed)
            time.sleep(2)
            shoot("10_no_dhcp.png")
        else:
            up = serial.wait_for("ftp: ftp://", 180)
            check("the dash starts and gets an address", up)
            if up:
                time.sleep(3)
                shoot("01_titles.png")
                if suite == "fallback":
                    fallback_checks()
                    for _ in range(2):
                        press(pad, "RT")
                    time.sleep(1)
                    shoot("08_extensions.png")
                elif suite == "delete":
                    delete_checks(pad, serial, shoot, arguments.dash_xbe)
                elif suite == "subfolders":
                    subfolder_checks(pad, serial, shoot)
                elif suite.startswith("disc"):
                    disc_checks(pad, serial, shoot, suite)
                else:
                    main_checks(xemu.pid, pad, serial, shoot, arguments)
    finally:
        watchdog.cancel()
        if xemu.poll() is None:
            os.killpg(xemu.pid, signal.SIGTERM)
            try:
                xemu.wait(20)
            except subprocess.TimeoutExpired:
                os.killpg(xemu.pid, signal.SIGKILL)
                xemu.wait(10)
        pad.close()
        if shots:
            (shots / "serial.log").write_text(serial.text())
        if arguments.keep:
            print(f"{suite}: kept {work}", flush=True)
        else:
            shutil.rmtree(work, ignore_errors=True)
    failed = [name for name, passed in results if not passed]
    print(f"\n{suite}: {len(results) - len(failed)} passed, {len(failed)} failed" + (f": {', '.join(failed)}" if failed else ""), flush=True)
    return 0 if not failed else 1


def run_suites(suites, arguments):
    """Runs several suites at once (up to --jobs xemus), each in a process of its own; the exit status: 0 when all passed."""
    started = time.monotonic()
    waiting = list(suites)
    running = {}
    statuses = {}
    while waiting or running:
        while waiting and len(running) < arguments.jobs:
            suite = waiting.pop(0)
            # Every argument but the suites (--suite NAME, --suite=NAME, and the names after --suite, "all" too).
            given, skip = [], False
            for argument in sys.argv[1:]:
                if skip:
                    skip = False
                    continue
                if argument == "--suite":
                    skip = True
                    continue
                if not argument.startswith("--suite="):
                    given.append(argument)
            command = [sys.executable, "-I", os.path.abspath(__file__)] + given + ["--suite", suite]
            log = open(pathlib.Path(tempfile.gettempdir()) / f"xodk_dash_{suite}_{os.getpid()}.log", "w")
            running[suite] = (subprocess.Popen(command, stdout=log, stderr=subprocess.STDOUT), log)
        for suite, (process, log) in list(running.items()):
            if process.poll() is not None:
                log.close()
                statuses[suite] = process.returncode
                print(f"{suite}: {'passed' if process.returncode == 0 else 'FAILED'} (log {log.name})", flush=True)
                del running[suite]
        time.sleep(1)
    print(f"\n{sum(1 for status in statuses.values() if status == 0)} of {len(statuses)} suites passed in {time.monotonic() - started:.0f} s")
    return 0 if all(status == 0 for status in statuses.values()) else 1


def main():
    global OXOS_ARTIFACTS
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("iso", help="the dash's disc image (make iso in sdk/tools/xodk_dash)")
    parser.add_argument("--dash-xbe", required=True, help="the dash's default.xbe, put on the disk as a dev build")
    parser.add_argument("--launch-xbe", required=True, help="a sample's default.xbe, put on the disk as a dev build that SITE LAUNCH starts")
    parser.add_argument("--sample-line", default="text_input:", help="what the sample prints when it starts")
    parser.add_argument("--suite", action="append", choices=SUITES + ["all"],
                        help="what to check, each in a boot of its own (repeatable; default main): main (FTP, discovery, the address editor, "
                        "the tabs, delete, SITE LAUNCH), delete (only deleting a build), "
                        "disc, disc-empty, disc-plain (START with the disc's title, no disc, a disc that is not an Xbox disc), "
                        "fallback (a kernel without the extension list), "
                        "debugger-on/off/broken (the extension list with oxos_gdb), no-dhcp; all: every one, --jobs at once")
    parser.add_argument("--jobs", type=int, default=4, help="xemus at once for several suites")
    parser.add_argument("--bios", help="an OXOS serial build (its serial log is read), for main, delete and no-dhcp")
    parser.add_argument("--bios-without-list", help="an OXOS serial build from before the extension list, for fallback")
    parser.add_argument("--oxos-artifacts", help="OXOS's build files for the debugger suites: bios.bin, oxos_gdb.xos, oxos_extensions.ini")
    parser.add_argument("--hdd", default=str(OXOS / "third_party/xemu_dashboard/xemu_dashboard.qcow2"))
    parser.add_argument("--xemu", default=shutil.which("xemu") or os.path.expanduser("~/.local/bin/xemu"))
    parser.add_argument("--shots", help="folder for the screenshots (with --window), one subfolder per suite")
    parser.add_argument("--sd", action="store_true", help="480p instead of 720p")
    parser.add_argument("--timeout", type=float, default=600)
    parser.add_argument("--keep", action="store_true", help="keep the run's work folder (xemu's log, the disk copy)")
    parser.add_argument("--xemu-arg", action="append", default=[], help="one more argument for xemu, repeatable (e.g. --xemu-arg=-trace ...)")
    parser.add_argument("--window", action="store_true", help="show xemu's window and take screenshots (by default it runs offscreen)")
    parser.add_argument("--window-lock", help="a lock file a --window run holds, so windowed runs take turns")
    arguments = parser.parse_args()
    if arguments.oxos_artifacts:
        OXOS_ARTIFACTS = pathlib.Path(arguments.oxos_artifacts)
    suites = arguments.suite or ["main"]
    if "all" in suites:
        suites = SUITES
    if len(suites) > 1:
        return run_suites(suites, arguments)
    if arguments.window and arguments.window_lock:
        lock = open(arguments.window_lock, "a")
        deadline = time.monotonic() + 1800
        while True:
            try:
                fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
                break
            except BlockingIOError:
                if time.monotonic() > deadline:
                    sys.exit("the window lock stayed taken for 30 minutes")
                time.sleep(2)
    return run_suite(suites[0], arguments)


if __name__ == "__main__":
    sys.exit(main())
