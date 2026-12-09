#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The xodk tool's screenshots on the build machine (tools/xodk/xodk.py screenshot): a stand-in debugger on a local TCP
port answers `monitor display` and memory reads from a made-up frame. Each pixel format, a pitch wider than the picture,
the run-length encoding of replies, a display that is off, an older debugger without `monitor display`, a frame
read elsewhere (--pixels, as VS Code's debug session does), and the shape a TV shows (480 lines as 4:3 or 16:9)."""
import json
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import zlib

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools", "xodk", "xodk.py")
LINEAR_VIEW = 0xF0000000
PHYSICAL = 0x3448000
failures = 0


def check(condition, what):
    global failures
    print(f"screenshot_host: {'PASS' if condition else 'FAIL'} {what}", flush=True)
    failures += 0 if condition else 1


def packet(body):
    return b"$" + body + b"#%02x" % (sum(body) & 0xFF)


def run_length_encoded(text):
    """GDB's run-length encoding of a reply, as some stubs send it: a run of 4 to 97 equal characters as X*n."""
    out = bytearray()
    index = 0
    while index < len(text):
        run = 1
        while index + run < len(text) and text[index + run] == text[index] and run < 97:
            run += 1
        if run >= 4 and chr(run - 1 + 29) not in "#$+-*":
            out += text[index:index + 1] + b"*" + bytes([run - 1 + 29])
        else:
            out += text[index:index + run]
        index += run
    return bytes(out)


class StandInDebugger(threading.Thread):
    """One gdb connection: `?`, qSupported, qRcmd (display), m, D."""

    def __init__(self, display_answer, memory, binary=False):
        super().__init__(daemon=True)
        self.binary = binary
        self.binary_reads = 0
        self.display_answer = display_answer
        self.memory = memory
        self.server = socket.create_server(("127.0.0.1", 0))
        self.server.settimeout(30)
        self.port = self.server.getsockname()[1]
        self.reads = 0

    def run(self):
        connection, _ = self.server.accept()
        connection.settimeout(30)
        pending = b""
        try:
            while True:
                data = connection.recv(65536)
                if not data:
                    return
                pending += data
                # Acknowledgements from the tool between packets are skipped; packets may arrive several at once.
                while True:
                    pending = pending.lstrip(b"+")
                    if not pending.startswith(b"$") or b"#" not in pending:
                        break
                    end = pending.index(b"#")
                    if len(pending) < end + 3:
                        break
                    body = pending[1:end]
                    pending = pending[end + 3:]
                    connection.sendall(b"+")
                    if body == b"?":
                        connection.sendall(packet(b"S05"))
                    elif body.startswith(b"qSupported"):
                        connection.sendall(packet(b"PacketSize=400" + (b";binary-upload+" if self.binary else b"")))
                    elif body.startswith(b"qRcmd,"):
                        connection.sendall(packet(b"O" + self.display_answer.encode().hex().encode()) + packet(b"OK"))
                    elif body.startswith(b"m"):
                        address, count = (int(field, 16) for field in body[1:].decode().split(","))
                        offset = address - LINEAR_VIEW - PHYSICAL
                        self.reads += 1
                        if offset < 0 or offset + count > len(self.memory):
                            connection.sendall(packet(b"E14"))
                        else:
                            connection.sendall(packet(run_length_encoded(self.memory[offset:offset + count].hex().encode())))
                    elif body.startswith(b"x") and self.binary:
                        address, count = (int(field, 16) for field in body[1:].decode().split(","))
                        offset = address - LINEAR_VIEW - PHYSICAL
                        self.binary_reads += 1
                        # Escapes as the debugger sends them; a reply stops before it would pass the packet size.
                        out = bytearray(b"b")
                        for byte in self.memory[offset:offset + count]:
                            piece = bytes([0x7D, byte ^ 0x20]) if byte in b"#$}*" else bytes([byte])
                            if len(out) + len(piece) > 0x400 - 8:
                                break
                            out += piece
                        connection.sendall(b"$" + bytes(out) + b"#%02x" % (sum(out) & 0xFF))
                    elif body == b"D":
                        connection.sendall(packet(b"OK"))
        except (OSError, socket.timeout):
            return
        finally:
            connection.close()


def png_rows(path):
    """An 8-bit RGB PNG's size and rows (filter 0 only, as the tool writes)."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n"
    position, idat, size = 8, b"", None
    while position < len(data):
        length, kind = struct.unpack(">I4s", data[position:position + 8])
        body = data[position + 8:position + 8 + length]
        if kind == b"IHDR":
            size = struct.unpack(">II", body[:8])
        elif kind == b"IDAT":
            idat += body
        position += 12 + length
    raw = zlib.decompress(idat)
    width, height = size
    stride = width * 3 + 1
    return width, height, [raw[y * stride + 1:(y + 1) * stride] for y in range(height)]


def frame(width, height, pitch, pixel_format):
    """A frame with a different colour in each pixel, and the RGB it should become."""
    memory = bytearray(pitch * height)
    expected = []
    for y in range(height):
        row = bytearray()
        for x in range(width):
            red, green, blue = (x * 37 + y * 11) & 255, (x * 5 + y * 71) & 255, (x * 113 + y * 3) & 255
            if pixel_format == "X8R8G8B8":
                memory[y * pitch + x * 4:y * pitch + x * 4 + 4] = bytes([blue, green, red, 0])
            elif pixel_format == "R5G6B5":
                red, green, blue = red & 0xF8, green & 0xFC, blue & 0xF8
                struct.pack_into("<H", memory, y * pitch + x * 2, (red >> 3) << 11 | (green >> 2) << 5 | blue >> 3)
                red, green, blue = red | red >> 5, green | green >> 6, blue | blue >> 5
            else:
                red, green, blue = red & 0xF8, green & 0xF8, blue & 0xF8
                struct.pack_into("<H", memory, y * pitch + x * 2, (red >> 3) << 10 | (green >> 3) << 5 | blue >> 3)
                red, green, blue = red | red >> 5, green | green >> 5, blue | blue >> 5
            row += bytes([red, green, blue])
        expected.append(bytes(row))
    return bytes(memory), expected


def screenshot(arguments):
    return subprocess.run([sys.executable, "-I", TOOL, "screenshot", *arguments], capture_output=True, text=True, timeout=60)


folder = tempfile.mkdtemp(prefix="screenshot_host_")
for pixel_format, width, height, pitch in (("X8R8G8B8", 300, 40, 1280), ("R5G6B5", 50, 7, 128), ("X1R5G5B5", 40, 5, 80)):
    memory, expected = frame(width, height, pitch, pixel_format)
    debugger = StandInDebugger(f"framebuffer 0x{PHYSICAL:x} width {width} height {height} pitch {pitch} format {pixel_format} gpu idle\n", memory)
    debugger.start()
    out = os.path.join(folder, f"{pixel_format}.png")
    result = screenshot([f"127.0.0.1:{debugger.port}", out])
    check(result.returncode == 0, f"{pixel_format}: the tool succeeds ({result.stderr.strip()})")
    if result.returncode == 0:
        got_width, got_height, rows = png_rows(out)
        check((got_width, got_height) == (width, height), f"{pixel_format}: {width} x {height}")
        check(rows == expected, f"{pixel_format}: every pixel, pitch {pitch} skipped past each row")
        # PacketSize 0x400: at most 508 bytes a reply.
        check(debugger.reads > 1 or len(memory) <= 508,
              f"{pixel_format}: read in packets the debugger's size allows ({debugger.reads})")
    if pixel_format == "R5G6B5":
        raw = os.path.join(folder, "pixels.raw")
        open(raw, "wb").write(memory)
        out = os.path.join(folder, "from_pixels.png")
        result = screenshot(["--pixels", raw, "--display", f"framebuffer 0x{PHYSICAL:x} width {width} height {height} pitch {pitch} format R5G6B5", out])
        check(result.returncode == 0 and png_rows(out)[2] == expected, "--pixels and --display make the same picture")

debugger = StandInDebugger(f"framebuffer 0x{PHYSICAL:x} width 4 height 2 pitch 16 format X8R8G8B8 gpu busy\n", bytes(32))
debugger.start()
result = screenshot([f"127.0.0.1:{debugger.port}", os.path.join(folder, "busy.png")])
check(result.returncode == 0, "a GPU still busy (its title stopped) changes nothing about the picture")

# Binary reads, with bytes that need escapes (so replies come back short and the rest is asked for again).
width, height, pitch = 200, 30, 832
memory = bytes((index * 7) & 255 for index in range(pitch * height))
debugger = StandInDebugger(f"framebuffer 0x{PHYSICAL:x} width {width} height {height} pitch {pitch} format X8R8G8B8 gpu busy put 0x1 get 0x0 status 0x1\n",
                           memory, binary=True)
debugger.start()
out = os.path.join(folder, "binary.png")
result = screenshot([f"127.0.0.1:{debugger.port}", out])
expected = [bytes(b for x in range(width) for b in (memory[y * pitch + x * 4 + 2], memory[y * pitch + x * 4 + 1], memory[y * pitch + x * 4]))
            for y in range(height)]
check(result.returncode == 0 and png_rows(out)[2] == expected, f"binary reads with escapes and short replies ({debugger.binary_reads} reads)")
check(debugger.binary_reads > 0 and debugger.reads == 0, "binary reads are used when the debugger offers them")

debugger = StandInDebugger("framebuffer none\n", b"")
debugger.start()
result = screenshot([f"127.0.0.1:{debugger.port}", os.path.join(folder, "off.png")])
check(result.returncode != 0 and "display is off" in result.stdout + result.stderr, "a display that is off is reported")

debugger = StandInDebugger("monitor commands: info, title, wait, launch\n", b"")
debugger.start()
result = screenshot([f"127.0.0.1:{debugger.port}", os.path.join(folder, "old.png")])
check(result.returncode != 0 and "0.6.8" in result.stdout + result.stderr, "an older debugger is named as too old")

# `xodk status`: the debugger's `monitor info` line as JSON, the host from XODK_CONSOLE when none is named.
STATUS_LINE = ("oxos_gdb name=oxos-gdb ip=10.0.0.9 mac=00:0D:3A:00:00:01 port=2159 transport=network attached=0 waiting=1 "
               "kernel=0.6.8 title_id=584F0001 title_name=My%20Title title=\\Device\\Harddisk0\\Partition1\\XODK-DEV\\my title\\default.xbe")
debugger = StandInDebugger(STATUS_LINE, b"")
debugger.start()
result = subprocess.run([sys.executable, "-I", TOOL, "status"], capture_output=True, text=True, timeout=60,
                        env={**os.environ, "XODK_CONSOLE": f"127.0.0.1:{debugger.port}"})
try:
    facts = json.loads(result.stdout.splitlines()[0])
except (IndexError, ValueError):
    facts = {}
check(result.returncode == 0 and facts.get("waiting") == "1" and facts.get("title_name") == "My Title"
      and facts.get("title", "").endswith("my title\\default.xbe"), f"status reads `monitor info` from XODK_CONSOLE ({result.stderr.strip()})")
check("wait for gdb" in result.stdout + result.stderr, "status says that titles wait for gdb")

# The shape the TV shows: 480-line frames 4:3, or 16:9 when the output or the console's widescreen setting says so.
def shaped(width, height, tail, *extra):
    memory = bytes((index * 13) & 255 for index in range(width * 4 * height))
    raw = os.path.join(folder, "shape.raw")
    open(raw, "wb").write(memory)
    out = os.path.join(folder, "shape.png")
    result = screenshot(["--pixels", raw, "--display", f"framebuffer 0x{PHYSICAL:x} width {width} height {height} pitch {width * 4} "
                         f"format X8R8G8B8 gpu idle{tail}", out, *extra])
    if result.returncode != 0:
        return None, None
    return png_rows(out), json.loads(result.stdout.splitlines()[-1])


for width, height, tail, extra, shown, what in (
        (640, 480, " aspect 4:3 widescreen_setting on", (), (854, 480), "480 lines with the widescreen setting on: 16:9"),
        (640, 480, " aspect 16:9", (), (854, 480), "480 lines with a widescreen output: 16:9"),
        (640, 480, " aspect 4:3 widescreen_setting off", (), (640, 480), "480 lines, widescreen off: 4:3 as read"),
        (640, 480, "", (), (640, 480), "an older debugger without the aspect fields: 4:3"),
        (720, 480, " aspect 4:3", (), (640, 480), "a 720-wide 480-line frame in 4:3: narrowed to 640"),
        (720, 480, " aspect 4:3 widescreen_setting on", ("--aspect", "4:3"), (640, 480), "--aspect 4:3 overrides the setting"),
        (640, 480, " aspect 4:3 widescreen_setting off", ("--aspect", "16:9"), (854, 480), "--aspect 16:9 overrides the setting"),
        (1280, 720, " aspect 16:9 widescreen_setting on", (), (1280, 720), "720p stays as read"),
        (1280, 720, " aspect 4:3", ("--aspect", "4:3"), (1280, 720), "a frame 16:9 already is never narrowed")):
    picture, facts = shaped(width, height, tail, *extra)
    size = picture and picture[:2]
    check(size == shown and facts["width"] == shown[0] and facts["frame_width"] == width, f"{what} ({size})")
picture, facts = shaped(64, 18, " aspect 16:9")
check(picture and picture[:2] == (64, 36) and all(picture[2][line * 2] == picture[2][line * 2 + 1] for line in range(18)),
      "a 1080i field (wider than 16:9) is shown twice as tall, each line twice")
picture, facts = shaped(64, 18, "")
check(picture and picture[:2] == (64, 18), "a frame wider than 16:9 with no widescreen report stays as read")
picture, facts = shaped(640, 480, " aspect 4:3 widescreen_setting on")
check(facts and facts["aspect"] == "16:9" and facts["output_aspect"] == "4:3" and facts["widescreen_setting"] == "on",
      "the facts name the shape, the output's aspect and the setting")

# A display that is on in a mode the debugger cannot place a frame in: it says so, with the registers it sent.
result = screenshot(["--pixels", os.path.join(folder, "shape.raw"), "--display",
                     "framebuffer none start 0x1fe0000 hend 0x77f vend 0x437 general 0x100030", os.path.join(folder, "none.png")])
check(result.returncode != 0 and "`monitor display`: framebuffer none" in result.stdout and "hend 0x77f" in result.stdout,
      "a mode the debugger cannot read is named, not reported as a display that is off")

print(f"screenshot_host: {failures} failed", flush=True)
sys.exit(1 if failures else 0)
