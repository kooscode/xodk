#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Forged frames on a running xemu's network, for run_pair.py: what another machine on the console's LAN could send
to pass for a console of a session. Each frame is a UDP datagram to the title's port whose IP source is a secure
address (0.9.9.9), once to the console's own address and once to the address of the interface for secure addresses
(0.0.0.1). A console that takes one hands its title's socket a datagram that never crossed an association; the
title's checks then fail, since its first datagram comes from an address that stands for no console.

The frames reach the console through a second network backend (a UDP socket) that is added, through the emulator's
monitor socket, to the hub xemu's NIC sits on.

    frames = ForgedFrames(xemu_folder, ethernet_address, port)
    frames.start()
    ...
    frames.stop()     # frames.sent says how many went out
"""

import json
import socket
import struct
import threading
import time

FORGED_SOURCE = bytes([0, 9, 9, 9])
SENDER_ETHERNET = bytes.fromhex("020000000001")
PERIOD = 0.5


def checksum(data):
    """The Internet checksum (RFC 1071) of data."""
    if len(data) % 2:
        data += b"\0"
    total = sum(struct.unpack(f"!{len(data) // 2}H", data))
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return ~total & 0xFFFF


def make_frame(ethernet, destination, port, text):
    """An Ethernet frame for the console with a UDP datagram from the forged source to destination."""
    payload = text.encode()
    datagram = struct.pack("!HHHH", port, port, 8 + len(payload), 0) + payload
    header = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 20 + len(datagram), 0x4321, 0, 64, 17, 0, FORGED_SOURCE, destination)
    header = header[:10] + struct.pack("!H", checksum(header)) + header[12:]
    return ethernet + SENDER_ETHERNET + b"\x08\x00" + header + datagram


class ForgedFrames:
    def __init__(self, folder, ethernet, port, console_address=bytes([10, 0, 2, 15])):
        self.folder = folder
        self.frames = [make_frame(ethernet, console_address, port, "ping forged"), make_frame(ethernet, bytes([0, 0, 0, 1]), port, "ping forged")]
        self.sent = 0
        self.stopping = False
        self.sender = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sender.bind(("127.0.0.1", 0))
        self.emulator = None
        self.thread = threading.Thread(target=self.run, daemon=True)

    def add_backend(self):
        """Adds a UDP backend to the hub of xemu's NIC: xemu takes frames on a port of its own and sends to ours."""
        free = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        free.bind(("127.0.0.1", 0))
        self.emulator = ("127.0.0.1", free.getsockname()[1])
        free.close()
        monitor = socket.socket(socket.AF_UNIX)
        monitor.settimeout(10)
        monitor.connect(str(self.folder / "run" / "qmp.sock"))
        stream = monitor.makefile("rw")
        stream.readline()
        ours = self.sender.getsockname()[1]
        for command in ({"execute": "qmp_capabilities"},
                        {"execute": "netdev_add", "arguments": {"type": "socket", "id": "forged", "udp": f"127.0.0.1:{ours}",
                                                                 "localaddr": f"127.0.0.1:{self.emulator[1]}"}},
                        {"execute": "netdev_add", "arguments": {"type": "hubport", "id": "forged-port", "hubid": 0, "netdev": "forged"}}):
            stream.write(json.dumps(command) + "\n")
            stream.flush()
            while True:
                reply = json.loads(stream.readline())
                if "error" in reply:
                    raise RuntimeError(f"xemu refused {command['execute']}: {reply['error'].get('desc')}")
                if "return" in reply:
                    break
        monitor.close()

    def start(self):
        self.add_backend()
        self.thread.start()

    def run(self):
        while not self.stopping:
            for frame in self.frames:
                self.sender.sendto(frame, self.emulator)
                self.sent += 1
            time.sleep(PERIOD)

    def stop(self):
        self.stopping = True
        if self.thread.is_alive():
            self.thread.join(timeout=5)
        self.sender.close()
