#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The Live sessions test as two consoles side by side in two offscreen xemus, against an online service on this PC:
builds the title as the host and as the guest, starts a copy of each xemu folder on free ports (`xodk xemu start`),
sends the host its title, waits for the host's "pair: host ready", then sends the guest its title and reads both
consoles' debug output until each has printed "live_sessions: done". Each console's result counts as one check of this
script, which prints "live_pair: PASS/FAIL ..." and "live_pair: done, N passed, M failed".

    python3 -I tests/live_sessions/run_pair.py --host-folder XEMU1 --guest-folder XEMU2 --output DIR
        [--server-image IMAGE --server-volume VOLUME --server-setting NAME=VALUE ... --separate-addresses]

Each xemu folder is one `xodk xemu setup` made (or a copy of one) whose console the service knows and whose hard disk
holds a user's account; the run works on copies in DIR, since a sign-in writes to the console's disk. Two xemus need
two free slots where runs are counted.

With --server-image and --separate-addresses the service is started in Docker in a network of its own, in which it
sees each console at another public address and the consoles reach each other (tests/online_logon/pair_network.py),
and stopped and removed at the end, its log kept in DIR: what two emulators on one PC need to connect to each other.
Without --separate-addresses the titles ask --dns for the service's names, and the two consoles must reach each other
by themselves.

The host prints its console address and its session before it is ready, and the guest's title gets both in a file
beside its executable (the guest is built with LIVE_SESSIONS_HOST_FILE=yes): for a service under test that hands out
its own address as every host's. --no-host-file leaves the guest with the search's result, as a title has it."""

import argparse
import pathlib
import re
import shutil
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
XODK = HERE.parent.parent
TOOL = XODK / "tools" / "xodk" / "xodk.py"
sys.path.insert(0, str(XODK / "tests" / "common"))
sys.path.insert(0, str(XODK / "tests" / "online_logon"))
import xemu_console  # noqa: E402
from debugger_log import DebuggerLog  # noqa: E402
from pair_network import PairNetwork, FIRST_SUBNET  # noqa: E402

PREFIX = "live_sessions: "
DONE_LINE = "live_sessions: done"
READY_LINE = "pair: host ready"
HOST_ADDRESS_LINE = re.compile(r"pair: host console address ([0-9a-f]{72})")
HOST_SESSION_LINE = re.compile(r"pair: host session ([0-9a-f]{16})")
HOST_FILE = "host_address.txt"

results = []


def check(condition, what):
    results.append(bool(condition))
    print(f"live_pair: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def tool(*arguments, seconds=60):
    result = subprocess.run([sys.executable, "-I", str(TOOL), *arguments], capture_output=True, text=True, timeout=seconds)
    return result.returncode, (result.stdout + result.stderr).strip()


def build_title(role, make_arguments, target):
    """Builds the title in a role and copies its folder to target; returns whether the build succeeded."""
    # A changed setting compiles nothing by itself: the title's one source is built again.
    (HERE / "main.cpp").touch()
    arguments = [f"LIVE_SESSIONS_ROLE={role}", *make_arguments]
    built = subprocess.run(["make", "-C", str(HERE), "-j8", *arguments], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print(f"live_pair: the {role}'s build failed", built.stdout[-2000:], built.stderr[-2000:], flush=True)
        return False
    xbox_dir = pathlib.Path(subprocess.run(["make", "-s", "-C", str(HERE), "print-xbox-dir", *arguments], capture_output=True, text=True,
                                           timeout=120).stdout.strip().splitlines()[-1])
    shutil.rmtree(target, ignore_errors=True)
    shutil.copytree(xbox_dir, target)
    return True


class Console:
    """One xemu on a copy of a folder, with the title sent to it and its debug output read."""

    def __init__(self, name, folder, title, output):
        self.name = name
        self.title = title
        self.output = output
        self.work = output / f"{name}_xemu"
        if self.work.exists():
            shutil.rmtree(self.work)
        self.work.mkdir(parents=True)
        for file_name in ("bios.bin", "hdd.qcow2", "eeprom.bin"):
            shutil.copyfile(folder / file_name, self.work / file_name)
        self.log = None
        self.started = False

    def start(self):
        self.started = True
        try:
            status = xemu_console.start(self.work)
        except RuntimeError as error:
            check(False, f"the {self.name}'s xemu starts ({error})")
            return False
        self.log = DebuggerLog(status["discoveryAddresses"][1])
        code, output = tool("deploy", str(self.title), "--name", "live_sessions", "--console", status["xodk.consoleAddress"], "--ftp",
                            status["xodk.ftpAddress"], "--active-address", status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150", seconds=200)
        check(code == 0, f"the {self.name}'s title is deployed ({output.splitlines()[-1] if output else ''})")
        return code == 0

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
            xemu_console.stop(self.work)

    def report(self):
        """Prints the title's lines and counts its result as one check."""
        lines = self.log.lines(PREFIX) if self.log is not None else []
        print("\n".join(f"    {self.name}: {line}" for line in lines if "PASS" in line or "FAIL" in line or "done" in line), flush=True)
        done = [line for line in lines if line.startswith(DONE_LINE)]
        check(bool(done) and done[-1].endswith(" 0 failed") and not [line for line in lines if line.startswith(PREFIX + "FAIL")],
              f"every check of the {self.name} passed: " + ("; ".join(done) if done else "no result line"))


def wait_for(consoles, text, seconds):
    """True once every console's debug output holds the text."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if all(text in console.text() for console in consoles):
            return True
        time.sleep(0.5)
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host-folder", type=pathlib.Path, required=True, help="the xemu folder of the host's console, with its user's account")
    parser.add_argument("--guest-folder", type=pathlib.Path, required=True, help="the xemu folder of the guest's console")
    parser.add_argument("--output", type=pathlib.Path, required=True, help="where the run's work folders and logs go")
    parser.add_argument("--dns", default="10.0.2.2", help="the service's DNS server as the consoles see it, without --separate-addresses")
    parser.add_argument("--seconds", type=int, default=900, help="the longest the two consoles may take once both run")
    parser.add_argument("--no-host-file", action="store_true", help="the guest uses the host's address from the search's result")
    parser.add_argument("--server-image", help="start the service from this Docker image, and stop it at the end")
    parser.add_argument("--server-volume", help="the Docker volume with the service's data")
    parser.add_argument("--server-setting", action="append", default=[], metavar="NAME=VALUE", help="an environment setting of the service")
    parser.add_argument("--server-name", default="xodk-live-sessions-server", help="the name of the service's container, and of its networks")
    parser.add_argument("--server-settle", type=float, default=6.0, help="seconds the service takes to come up")
    parser.add_argument("--separate-addresses", action="store_true", help="give each console a public address of its own (with --server-image)")
    parser.add_argument("--no-quality-lookup", action="store_true",
                        help="the guest connects without a quality lookup first, so that the key exchange is the consoles' first contact")
    parser.add_argument("--blocked-direct", action="store_true",
                        help="with --separate-addresses: nothing passes between the two consoles, each reaches the service alone")
    parser.add_argument("--make-setting", action="append", default=[], metavar="NAME=VALUE", help="a make variable for both builds of the title")
    parser.add_argument("--restricted-nat", action="store_true",
                        help="with --separate-addresses: a console's router passes the other console's datagrams only once its own console "
                             "has sent to that console, so the two meet through the service's request to open a NAT")
    arguments = parser.parse_args()
    if arguments.separate_addresses and not arguments.server_image:
        parser.error("--separate-addresses starts the service itself: name its image with --server-image")
    if arguments.server_image and not arguments.separate_addresses:
        parser.error("two xemus behind one address do not reach each other: start the service with --separate-addresses")

    arguments.output.mkdir(parents=True, exist_ok=True)
    dns = f"{FIRST_SUBNET}.1" if arguments.separate_addresses else arguments.dns
    host_title = arguments.output / "host_title"
    guest_title = arguments.output / "guest_title"
    guest_settings = [] if arguments.no_host_file else ["LIVE_SESSIONS_HOST_FILE=yes"]
    if arguments.no_quality_lookup:
        guest_settings.append("LIVE_SESSIONS_NO_LOOKUP=yes")
    common = [f"LIVE_SESSIONS_DNS={dns}", *arguments.make_setting]
    built = build_title("host", common, host_title) and build_title("guest", [*common, *guest_settings], guest_title)
    check(built, "the title builds as the host and as the guest")
    if not built:
        print("live_pair: done, 0 passed, 1 failed", flush=True)
        return 1

    host = Console("host", arguments.host_folder, host_title, arguments.output)
    guest = Console("guest", arguments.guest_folder, guest_title, arguments.output)
    network = None
    try:
        if arguments.separate_addresses:
            network = PairNetwork(arguments.server_image, arguments.server_volume, arguments.server_setting, arguments.output / "relay.log",
                                  arguments.server_name, arguments.restricted_nat, arguments.blocked_direct)
            network.start(arguments.server_settle)
            print(f"live_pair: the service answers at {network.address}", flush=True)
        ready = host.start() and wait_for([host], READY_LINE, 300)
        check(ready, "the host signs in, hosts its session and opens its sockets")
        if ready:
            address = HOST_ADDRESS_LINE.search(host.text())
            session = HOST_SESSION_LINE.search(host.text())
            if address and session and not arguments.no_host_file:
                (guest_title / HOST_FILE).write_text(f"{address.group(1)} {session.group(1)}\n")
            finished = guest.start() and wait_for([host, guest], DONE_LINE, arguments.seconds)
            check(finished, f"both consoles finish within {arguments.seconds} s")
    finally:
        guest.stop()
        host.stop()
        if network is not None:
            network.stop(arguments.output / "server.log")
    host.report()
    guest.report()
    failed = results.count(False)
    print(f"live_pair: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
