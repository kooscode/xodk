#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The xodk tool's serial bridge on the build machine (tools/xodk/xodk.py serial-bridge): a pseudo-terminal stands in
for the console's serial port. The splitter's cases (packets, acks, log text, O packets, broken packets), then the
bridge itself: gdb's bytes reach the port, the console's packets reach gdb, its log lines are printed, and a keepalive
NUL goes to the console every few seconds between gdb's packets."""
import importlib.util
import os
import pty
import socket
import subprocess
import sys
import time

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "tools", "xodk", "xodk.py")
failures = 0


def check(condition, what):
    global failures
    print(f"serial_bridge_host: {'PASS' if condition else 'FAIL'} {what}", flush=True)
    failures += 0 if condition else 1


def serial_port():
    """A pseudo-terminal standing in for the console's serial port: the console's end, and the port's name. The test does
    not keep the port's end open itself (the bridge refuses a port another process holds)."""
    console, device = pty.openpty()
    name = os.ttyname(device)
    os.close(device)
    return console, name


def packet(body):
    return b"$" + body + b"#%02x" % (sum(body) & 0xFF)


spec = importlib.util.spec_from_file_location("xodk_tool", TOOL)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

splitter = tool.SerialSplitter()
check(splitter.feed(b"OXOS kernel\r\n-- a log line +5\n") == [("log", "OXOS kernel"), ("log", "-- a log line +5")],
      "log lines, and + and - in them while gdb waits for no ack")
splitter.sent_packet(packet(b"?"))
check(splitter.feed(b"+" + packet(b"S05")) == [("gdb", b"+"), ("gdb", packet(b"S05"))], "an ack and a packet go to gdb")
check(splitter.feed(b"cost $5 today\n") == [("log", "cost $5 today")], "a $ in a log line stays log text")
check(splitter.feed(b"$bad#00\n") == [("log", "$bad#00")], "a packet with a wrong checksum is log text")
output = packet(b"O" + b"hello\n".hex().encode())
check(splitter.feed(output) == [("gdb", output), ("log", "hello")], "an O packet goes to gdb and is logged")
check(splitter.feed(b"par") == [] and splitter.feed(b"tial\n") == [("log", "partial")], "a line split across reads")

# The keepalive goes only between gdb's packets: the tracker follows packets split across reads.
tracker = tool.PacketTracker()
tracker.feed(b"$qSupp")
inside = not tracker.between_packets()
tracker.feed(b"orted#3")
still_inside = not tracker.between_packets()
tracker.feed(b"7")
check(inside and still_inside and tracker.between_packets(), "the tracker sees a packet's end only after its two checksum digits")
tracker.feed(b"+")
check(tracker.between_packets(), "an ack is between packets")
check(tool.KEEPALIVE not in (b"\xfd", b"P"), "the keepalive is never a Modxo power-button byte")

# The bridge on a pseudo-terminal, gdb's side on a free local port.
console, name = serial_port()
bridge = subprocess.Popen([sys.executable, "-I", TOOL, "serial-bridge", name, "--port", "0"],
                          stdout=subprocess.PIPE, text=True)
try:
    first = bridge.stdout.readline().strip()
    port = int(first.rsplit(":", 1)[1])
    check(first.startswith("xodk: serial bridge for "), f"the bridge says where it listens ({first})")
    with socket.create_connection(("127.0.0.1", port), timeout=5) as gdb:
        gdb.sendall(packet(b"?"))
        deadline = time.monotonic() + 5
        received = b""
        while len(received) < len(packet(b"?")) and time.monotonic() < deadline:
            received += os.read(console, 64)
        check(received == packet(b"?"), "gdb's packet reaches the serial port")
        os.write(console, b"booting\n+" + packet(b"S05"))
        gdb.settimeout(5)
        answer = b""
        while len(answer) < 1 + len(packet(b"S05")):
            answer += gdb.recv(64)
        check(answer == b"+" + packet(b"S05"), "the console's ack and packet reach gdb, without the log line")
    check(bridge.stdout.readline().strip() == "console: booting", "the console's log line is printed")
    # The keepalive: a NUL every few seconds, nothing else of the bridge's own. Two of them, with 3 s to spare: a loaded
    # machine wakes the bridge late.
    os.set_blocking(console, False)
    extra = b""
    deadline = time.monotonic() + tool.KEEPALIVE_SECONDS * 2 + 3
    while len(extra) < 2 and time.monotonic() < deadline:
        try:
            extra += os.read(console, 64)
        except BlockingIOError:
            time.sleep(0.05)
    check(len(extra) >= 2 and extra == tool.KEEPALIVE * len(extra), f"the bridge sends the console only its keepalive ({extra!r})")
finally:
    bridge.terminate()
    bridge.wait(timeout=10)
    os.close(console)

# A port another process holds is refused, naming it (the tool finds the holder through /proc: Linux only).
if sys.platform.startswith("linux"):
    console, name = serial_port()
    holder = subprocess.Popen(["sleep", "30"], stdin=open(name))
    try:
        refused = subprocess.run([sys.executable, "-I", TOOL, "serial-bridge", name, "--port", "0"], capture_output=True,
                                 text=True, timeout=20)
        check(refused.returncode != 0 and f"in use by process {holder.pid} (sleep 30)" in refused.stdout,
              f"a held port is refused ({refused.stdout.strip()})")
    finally:
        holder.kill()
        holder.wait(timeout=10)
        os.close(console)

# A boot: gdb's bytes wait from the kernel's banner until the debugger says it is ready, then go.
console, name = serial_port()
bridge = subprocess.Popen([sys.executable, "-I", TOOL, "serial-bridge", name, "--port", "0"], stdout=subprocess.PIPE, text=True)
try:
    port = int(bridge.stdout.readline().strip().rsplit(":", 1)[1])
    with socket.create_connection(("127.0.0.1", port), timeout=5) as gdb:
        os.write(console, b"OXOS kernel (Nov 29 2026 17:59:23): quick boot\n")
        bridge.stdout.readline()
        gdb.sendall(packet(b"qSupported"))
        time.sleep(1)
        os.set_blocking(console, False)
        try:
            early = os.read(console, 256)
        except BlockingIOError:
            early = b""
        check(early == b"", "nothing reaches a booting console")
        os.set_blocking(console, True)
        os.write(console, b"gdb: stub ready\n")
        late = b""
        deadline = time.monotonic() + 5
        while len(late) < len(packet(b"qSupported")) and time.monotonic() < deadline:
            late += os.read(console, 256)
        check(late.rstrip(tool.KEEPALIVE) == packet(b"qSupported"), "the held packet goes once the debugger is ready")
finally:
    bridge.terminate()
    bridge.wait(timeout=10)
    os.close(console)

# --status: once at the start, a pause (`?`), `monitor info` and a detach, answered by a stand-in for OXOS's debugger.
STATUS = "oxos_gdb name=kit ip=0.0.0.0 mac=00:50:f2:00:00:11 port=2159 transport=both attached=0 waiting=0 kernel=0.5.13 title=\\x.xbe"
console, name = serial_port()
bridge = subprocess.Popen([sys.executable, "-I", TOOL, "serial-bridge", name, "--port", "0", "--status"],
                          stdout=subprocess.PIPE, text=True)
try:
    bridge.stdout.readline()
    seen = []
    buffer = b""
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline and b"$D#" not in buffer:
        buffer += os.read(console, 256)
        while b"#" in buffer and len(buffer) >= buffer.index(b"#") + 3:
            end = buffer.index(b"#") + 3
            sent, buffer = buffer[:end].lstrip(b"+"), buffer[end:]
            if b"$D#" in sent:
                buffer = sent + buffer
                break
            body = sent[1:-3]
            seen.append(body)
            if body == b"?":
                os.write(console, b"+" + packet(b"S05"))
            elif body.startswith(b"qRcmd,"):
                os.write(console, b"+" + packet(b"O" + (STATUS + "\n").encode().hex().encode()) + packet(b"OK"))
    os.write(console, b"+" + packet(b"OK"))
    check(seen == [b"?", b"qRcmd," + b"info".hex().encode()] and b"$D#" in buffer, f"pause, monitor info, detach ({seen})")
    lines = [bridge.stdout.readline().strip() for _ in range(2)]
    check(f"xodk: status: {STATUS}" in lines, f"the status line is printed ({lines})")
finally:
    bridge.terminate()
    bridge.wait(timeout=10)
    os.close(console)

print(f"serial_bridge_host: {failures} failed", flush=True)
sys.exit(1 if failures else 0)
