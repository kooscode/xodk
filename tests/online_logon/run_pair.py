#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Runs the sign-in test title as two consoles side by side, a host and a guest whose users are friends on the
service (builds with ONLINE_LOGON_ROLE=host and ONLINE_LOGON_ROLE=guest), in two offscreen xemus:

    run_pair.py --host-folder XEMU1 --guest-folder XEMU2 --host-title XBOX1 --guest-title XBOX2 \\
        --host-ports 20000 --guest-ports 20100 --output DIR [--server-image IMAGE --server-volume VOLUME ...]

Each xemu folder is one `xodk xemu setup` made (or a copy of one) whose console the service knows and whose disk holds
the user's account; each port base gives that xemu a hundred forwarded ports of its own. With --server-image the
service is started in Docker first, its ports on 127.0.0.1 only, and stopped and removed at the end. With
--separate-addresses as well it is started in a network of its own in which it sees each console at another public
address and the consoles reach each other (pair_network.py): what builds with ONLINE_LOGON_PEER=yes need, with the
address the run prints as their ONLINE_LOGON_DNS. The host starts
first; the guest starts when the host's log says that it is ready. A host built with ONLINE_LOGON_PEER=yes prints its
console address before that, and the guest's title then gets it in a file beside its executable (a copy of the title's
folder in DIR), for a service that hands out its own address as every host's. With --forged-frames the host's xemu
also gets, from then on, frames a machine on its LAN could forge to pass for a console of the session
(forged_frames.py): a host that takes one fails its checks. The run writes each console's debug
text, a capture of each guest's network traffic and the service's log into DIR and prints one result line a console;
its exit status is 0 when both consoles finished without a failed check."""

import argparse
import json
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import time

REPOSITORY = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPOSITORY / "tests" / "common"))
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from debugger_log import DebuggerLog  # noqa: E402
from forged_frames import ForgedFrames  # noqa: E402
from pair_network import PairNetwork, FIRST_SUBNET  # noqa: E402

SERVER_NAME = "xodk-online-pair-server"
DONE_LINE = "online_logon: done"
READY_LINE = "pair: host ready"
HOST_ADDRESS_LINE = re.compile(r"pair: host console address ([0-9a-f]{72})")
HOST_ADDRESS_FILE = "host_address.txt"


def port_arguments(base):
    """The forwarded ports of one xemu, from its base."""
    return ["--ftp-port", str(base + 1), "--gdb-port", str(base + 2), "--http-port", str(base + 3), "--ftp-passive-ports",
            f"{base + 10}-{base + 19}", "--launcher-discovery-port", str(base + 4), "--debugger-discovery-port", str(base + 5)]


class Console:
    """One xemu with the title deployed to it and its debug text read."""

    def __init__(self, name, tool, folder, title, base, output):
        self.name = name
        self.tool = tool
        self.folder = folder
        self.title = title
        self.base = base
        self.output = output
        self.log = None
        self.started = False

    def run_tool(self, arguments, seconds):
        return subprocess.run([sys.executable, "-I", str(self.tool)] + arguments, capture_output=True, text=True, timeout=seconds)

    def start(self):
        self.started = True
        started = self.run_tool(["xemu", "start", str(self.folder)] + port_arguments(self.base), 300)
        if started.returncode != 0:
            raise RuntimeError(f"{self.name}: xemu did not start: {started.stdout[-400:]}{started.stderr[-400:]}")
        self.capture_network()
        deployed = self.run_tool(["deploy", str(self.title), "--name", "online_logon", "--no-wait", "--console", f"127.0.0.1:{self.base + 2}",
                                  "--ftp", f"127.0.0.1:{self.base + 1}"], 120)
        if deployed.returncode != 0:
            raise RuntimeError(f"{self.name}: the title was not deployed: {deployed.stdout[-400:]}{deployed.stderr[-400:]}")
        self.log = DebuggerLog(f"127.0.0.1:{self.base + 5}")

    def capture_network(self):
        """Has xemu write the guest's network traffic into a capture file, through its monitor socket."""
        monitor = socket.socket(socket.AF_UNIX)
        monitor.settimeout(10)
        monitor.connect(str(self.folder / "run" / "qmp.sock"))
        stream = monitor.makefile("rw")
        stream.readline()
        for command in ({"execute": "qmp_capabilities"},
                        {"execute": "object-add", "arguments": {"qom-type": "filter-dump", "id": "dump", "netdev": "xemu-netdev",
                                                                 "file": str(self.output / f"{self.name}.pcap"), "maxlen": 65535}}):
            stream.write(json.dumps(command) + "\n")
            stream.flush()
            while True:
                reply = json.loads(stream.readline())
                if "return" in reply or "error" in reply:
                    break
        monitor.close()

    def text(self):
        if self.log is None:
            return ""
        with self.log.lock:
            return self.log.text.decode(errors="replace")

    def stop(self):
        if self.log is not None:
            self.log.stop()
            (self.output / f"{self.name}.log").write_text(self.text())
        if self.started:
            try:
                self.run_tool(["xemu", "stop", str(self.folder)] + port_arguments(self.base), 60)
            except subprocess.TimeoutExpired:
                print(f"run_pair: {self.name}: xemu did not stop in time")

    def result_line(self):
        for line in self.text().splitlines():
            if DONE_LINE in line:
                return line.strip()
        return None


def wait_for(consoles, text, seconds):
    """True once every console's debug text holds the text."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if all(text in console.text() for console in consoles):
            return True
        time.sleep(0.5)
    return False


def start_server(arguments):
    command = ["docker", "run", "-d", "--name", SERVER_NAME, "-p", "127.0.0.1:53:53/udp", "-p", "127.0.0.1:88:88/udp", "-p",
               "127.0.0.1:3074:3074/udp", "-p", f"127.0.0.1:{arguments.server_http_port}:80", "-e", "HOST_IP=10.0.2.2"]
    if arguments.server_volume:
        command += ["-v", f"{arguments.server_volume}:/data"]
    for setting in arguments.server_setting:
        command += ["-e", setting]
    started = subprocess.run(command + [arguments.server_image], capture_output=True, text=True, timeout=120)
    if started.returncode != 0:
        raise RuntimeError(f"the service did not start: {started.stderr[-400:]}")
    time.sleep(arguments.server_settle)


def stop_server(output, since):
    logged = subprocess.run(["docker", "logs", "--since", since, SERVER_NAME], capture_output=True, text=True, timeout=60)
    (output / "server.log").write_text(logged.stdout + logged.stderr)
    subprocess.run(["docker", "stop", SERVER_NAME], capture_output=True, timeout=60)
    subprocess.run(["docker", "rm", SERVER_NAME], capture_output=True, timeout=60)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host-folder", type=pathlib.Path, required=True)
    parser.add_argument("--guest-folder", type=pathlib.Path, required=True)
    parser.add_argument("--host-title", type=pathlib.Path, required=True, help="the build/xbox folder of the host's build")
    parser.add_argument("--guest-title", type=pathlib.Path, required=True)
    parser.add_argument("--host-ports", type=int, required=True, help="the first of a hundred free ports for the host's xemu")
    parser.add_argument("--guest-ports", type=int, required=True)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    parser.add_argument("--tool", type=pathlib.Path, default=REPOSITORY / "tools" / "xodk" / "xodk.py")
    parser.add_argument("--seconds", type=int, default=600, help="the longest the two consoles may take")
    parser.add_argument("--server-image", help="start the service from this Docker image, and stop it at the end")
    parser.add_argument("--server-volume", help="the Docker volume with the service's data")
    parser.add_argument("--server-setting", action="append", default=[], metavar="NAME=VALUE", help="an environment setting of the service")
    parser.add_argument("--server-http-port", type=int, default=8085)
    parser.add_argument("--server-settle", type=float, default=6.0, help="seconds the service takes to come up")
    parser.add_argument("--separate-addresses", action="store_true",
                        help=f"give each console a public address of its own; the titles' ONLINE_LOGON_DNS is then {FIRST_SUBNET}.1")
    parser.add_argument("--server-name", default=SERVER_NAME, help="the name of the service's container, and of its networks")
    parser.add_argument("--forged-frames", action="store_true",
                        help="send the host frames from its LAN with a secure address as their source, to the port given")
    parser.add_argument("--forged-port", type=int, default=3000, help="the UDP port of the forged datagrams: the titles' own")
    arguments = parser.parse_args()

    arguments.output.mkdir(parents=True, exist_ok=True)
    since = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
    host = Console("host", arguments.tool, arguments.host_folder, arguments.host_title, arguments.host_ports, arguments.output)
    guest = Console("guest", arguments.tool, arguments.guest_folder, arguments.guest_title, arguments.guest_ports, arguments.output)
    server_started = False
    network = None
    forged = None
    try:
        if arguments.server_image and arguments.separate_addresses:
            network = PairNetwork(arguments.server_image, arguments.server_volume, arguments.server_setting, arguments.output / "relay.log",
                                  arguments.server_name)
            network.start(arguments.server_settle)
            print(f"run_pair: the service answers at {network.address}")
        elif arguments.server_image:
            start_server(arguments)
            server_started = True
        host.start()
        if not wait_for([host], READY_LINE, 180):
            print("run_pair: the host did not get as far as advertising its session")
        else:
            named = HOST_ADDRESS_LINE.search(host.text())
            if named and arguments.forged_frames:
                # The console's Ethernet address follows its two IPv4 addresses and its port.
                forged = ForgedFrames(arguments.host_folder, bytes.fromhex(named.group(1)[20:32]), arguments.forged_port)
                forged.start()
            if named:
                guest.title = arguments.output / "guest_title"
                shutil.rmtree(guest.title, ignore_errors=True)
                shutil.copytree(arguments.guest_title, guest.title)
                (guest.title / HOST_ADDRESS_FILE).write_text(named.group(1))
            guest.start()
            if not wait_for([host, guest], DONE_LINE, arguments.seconds):
                print(f"run_pair: the consoles did not both finish within {arguments.seconds} s")
    finally:
        if forged is not None:
            forged.stop()
            print(f"run_pair: {forged.sent} forged frames were sent to the host")
        guest.stop()
        host.stop()
        if network is not None:
            network.stop(arguments.output / "server.log")
        if server_started:
            stop_server(arguments.output, since)

    failed = False
    for console in (host, guest):
        line = console.result_line()
        print(f"{console.name}: {line if line else 'no result line'}")
        failed = failed or line is None or not line.endswith(" 0 failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
