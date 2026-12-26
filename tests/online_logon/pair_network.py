#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""A network on this PC in which two xemus are two consoles behind a NAT each, for run_pair.py: the service sees each
console at a public address of its own, and a datagram one console sends to the other's public address and port
reaches that console, as between two routers that keep one mapping for every sender. With restricted=True each
router passes a datagram from the other console only once its own console has sent to that console, so the first
datagram one console sends the other is lost and the two meet through the service's request to open a NAT. With
blocked=True nothing passes between the two consoles at all: each reaches the service alone.

Two xemus with user-mode networking reach this PC but not each other, and a service in Docker sees both at one
address, so it takes them for two consoles behind one NAT. Here the service's container sits on two Docker networks.
Its DNS and Kerberos ports are published on the first network's address on this PC, and that address is the one it
hands out as its own; its gateway port is not published. A relay listens on the gateway's port at that address
instead. The first console that sends to it gets a public port on the first network's address, the second one a port
on the second network's address, and the relay passes each console's datagrams on to the service from there, so the
service sees two addresses. A datagram that arrives at a console's public port from anything but the service is from
the other console: the relay hands it to the console from a port it keeps for that sender, and what the console sends
back to that port leaves from the console's public port.

    network = PairNetwork(image, volume, settings, log_path)
    network.start()          # the address for the title's ONLINE_LOGON_DNS is network.address
    ...
    network.stop(server_log_path)
"""

import select
import socket
import subprocess
import threading
import time

GATEWAY_PORT = 3074
# Docker networks no other use on this PC is known to take; the PC is .1 and the service .2 on each.
FIRST_SUBNET = "172.29.71"
SECOND_SUBNET = "172.29.72"


def run_docker(arguments, seconds=120, check=True):
    done = subprocess.run(["docker"] + arguments, capture_output=True, text=True, timeout=seconds)
    if check and done.returncode != 0:
        raise RuntimeError(f"docker {' '.join(arguments[:3])} failed: {done.stderr.strip()[-400:]}")
    return done


class RelayConsole:
    """One console as the relay knows it: where its datagrams come from, its public socket, a socket for each sender."""

    def __init__(self, number, flow, public, service):
        self.number = number
        self.flow = flow          # the address its xemu sends from
        self.public = public      # what the service and the other console see it as
        self.service = service    # the service's gateway port on this console's network
        self.senders = {}         # socket -> the other console's address, and back
        self.sockets = {}
        self.sent_to = set()      # the numbers of the consoles it has sent a datagram to


class Relay:
    """The gateway port as the consoles see it, and a NAT for each of the two consoles."""

    def __init__(self, subnets, log_path, restricted=False, blocked=False):
        self.subnets = subnets
        self.restricted = restricted
        self.blocked = blocked
        self.log = open(log_path, "w")
        self.listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.listener.bind((f"{subnets[0]}.1", GATEWAY_PORT))
        self.consoles = []
        self.stopping = False
        self.started = time.monotonic()
        self.thread = threading.Thread(target=self.run, daemon=True)

    def note(self, text):
        self.log.write(f"{time.monotonic() - self.started:9.3f} {text}\n")
        self.log.flush()

    def console_of(self, flow):
        for console in self.consoles:
            if console.flow == flow:
                return console
        if len(self.consoles) == len(self.subnets):
            self.note(f"a third sender {flow} has no public address: dropped")
            return None
        subnet = self.subnets[len(self.consoles)]
        public = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        public.bind((f"{subnet}.1", 0))
        console = RelayConsole(len(self.consoles) + 1, flow, public, (f"{subnet}.2", GATEWAY_PORT))
        self.consoles.append(console)
        self.note(f"console {console.number} sends from {flow}; its public address is {public.getsockname()}")
        return console

    def run(self):
        while not self.stopping:
            sockets = [self.listener]
            for console in self.consoles:
                sockets.append(console.public)
                sockets.extend(console.senders)
            readable, _, _ = select.select(sockets, [], [], 0.2)
            for ready in readable:
                data, source = ready.recvfrom(4096)
                self.pass_on(ready, data, source)

    def pass_on(self, ready, data, source):
        kind = "key exchange" if data[:4] == b"\0\0\0\0" else "packet"
        if ready is self.listener:
            console = self.console_of(source)
            if console is not None:
                console.public.sendto(data, console.service)
                self.note(f"console {console.number} to the service: {len(data)} bytes, {kind}")
            return
        for console in self.consoles:
            if ready is console.public and source == console.service:
                self.listener.sendto(data, console.flow)
                self.note(f"the service to console {console.number}: {len(data)} bytes, {kind}")
            elif ready is console.public:
                # From another console. A restricted router passes it only when its console has sent to that one.
                if self.blocked:
                    self.note(f"{source} to console {console.number}: {len(data)} bytes, {kind}: dropped, nothing passes between the consoles")
                    continue
                other = next((candidate for candidate in self.consoles if candidate.flow == source), None)
                if other is not None:
                    other.sent_to.add(console.number)
                if self.restricted and (other is None or other.number not in console.sent_to):
                    self.note(f"{source} to console {console.number}: {len(data)} bytes, {kind}: dropped, the console has not sent there")
                    continue
                # Handed on from a port of its own, so that the answer finds its way back.
                sender = console.sockets.get(source)
                if sender is None:
                    sender = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                    sender.bind((f"{self.subnets[0]}.1", 0))
                    console.sockets[source] = sender
                    console.senders[sender] = source
                    self.note(f"console {console.number} sees {source} as {sender.getsockname()}")
                sender.sendto(data, console.flow)
                self.note(f"{source} to console {console.number}: {len(data)} bytes, {kind}")
            elif ready in console.senders and source == console.flow:
                other = next((candidate for candidate in self.consoles if candidate.flow == console.senders[ready]), None)
                if other is not None:
                    console.sent_to.add(other.number)
                console.public.sendto(data, console.senders[ready])
                self.note(f"console {console.number} to {console.senders[ready]}: {len(data)} bytes, {kind}")

    def stop(self):
        self.stopping = True
        if self.thread.is_alive():
            self.thread.join(timeout=5)
        self.log.close()


class PairNetwork:
    """The two Docker networks, the service's container on both and the relay."""

    def __init__(self, image, volume, settings, log_path, name="xodk-online-pair", restricted=False, blocked=False):
        self.restricted = restricted
        self.blocked = blocked
        self.image = image
        self.volume = volume
        self.settings = settings
        self.log_path = log_path
        self.name = name
        self.subnets = (FIRST_SUBNET, SECOND_SUBNET)
        self.address = f"{FIRST_SUBNET}.1"
        self.networks = (f"{name}-first", f"{name}-second")
        self.relay = None
        self.since = None

    def start(self, settle=6.0):
        self.since = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
        for network, subnet in zip(self.networks, self.subnets):
            run_docker(["network", "create", "--subnet", f"{subnet}.0/24", "--gateway", f"{subnet}.1", network])
        command = ["run", "-d", "--name", self.name, "--network", self.networks[0], "--ip", f"{self.subnets[0]}.2", "-p",
                   f"{self.address}:53:53/udp", "-p", f"{self.address}:88:88/udp", "-e", f"HOST_IP={self.address}"]
        if self.volume:
            command += ["-v", f"{self.volume}:/data"]
        for setting in self.settings:
            command += ["-e", setting]
        run_docker(command + [self.image])
        run_docker(["network", "connect", "--ip", f"{self.subnets[1]}.2", self.networks[1], self.name])
        self.relay = Relay(self.subnets, self.log_path, self.restricted, self.blocked)
        self.relay.thread.start()
        time.sleep(settle)

    def stop(self, server_log_path):
        if self.relay is not None:
            self.relay.stop()
        if self.since is not None:
            logged = run_docker(["logs", "--since", self.since, self.name], 60, check=False)
            with open(server_log_path, "w") as log:
                log.write(logged.stdout + logged.stderr)
        run_docker(["stop", self.name], 60, check=False)
        run_docker(["rm", self.name], 60, check=False)
        for network in self.networks:
            run_docker(["network", "rm", network], 60, check=False)
