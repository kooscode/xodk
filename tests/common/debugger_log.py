#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""A console's debug text for the tests that run in xemu (tests/pad_input, tests/memory_units): read from the debugger's
log ring (OXOS-LOG) on its forwarded UDP discovery port by a thread of its own."""

import re
import socket
import threading
import time

LOG_HEADER = re.compile(rb"OXOS-LOG from=(\d+) next=(\d+) dropped=(\d+)\n")


class DebuggerLog:
    """The console's debug text, read from the debugger's log ring on its forwarded UDP discovery port by a thread of its
    own, which keeps asking while the pad is driven (text no one reads in time is lost)."""

    def __init__(self, address):
        host, _, port = address.rpartition(":")
        self.address = (socket.gethostbyname(host), int(port))
        self.socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.socket.settimeout(0.5)
        self.position = 0
        self.dropped = 0
        self.text = b""
        self.lock = threading.Lock()
        self.stopping = threading.Event()
        self.thread = threading.Thread(target=self.read, daemon=True)
        self.thread.start()

    def read(self):
        while not self.stopping.is_set():
            self.socket.sendto(f"OXOS-LOG? {self.position}".encode(), self.address)
            try:
                answer, _ = self.socket.recvfrom(4096)
            except socket.timeout:
                continue
            match = LOG_HEADER.match(answer)
            # An answer to an earlier question that came after its timeout starts before the text already kept.
            if not match or int(match.group(1)) < self.position:
                continue
            with self.lock:
                self.position = int(match.group(2))
                self.dropped += int(match.group(3))
                self.text += answer[match.end():]
            if not answer[match.end():]:
                time.sleep(0.05)

    def stop(self):
        self.stopping.set()
        self.thread.join(5)
        self.socket.close()

    def wait_for(self, text, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            with self.lock:
                if text.encode() in self.text:
                    return True
            time.sleep(0.1)
        return False

    def lines(self, prefix):
        with self.lock:
            text = self.text.decode(errors="replace")
        return [line for line in text.splitlines() if line.startswith(prefix)]
