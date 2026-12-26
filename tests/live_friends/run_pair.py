#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The Live friends test as two consoles side by side in two offscreen xemus, against an online service on this PC:
builds the title as the first and as the second console, starts a copy of each xemu folder on free ports
(`xodk xemu start`), sends the first its title, waits for its "pair: first ready", then sends the second its title and
reads both consoles' debug output until each has printed "live_friends: done". Each console's result counts as one
check of this script, which prints "friends_pair: PASS/FAIL ..." and "friends_pair: done, N passed, M failed".

    python3 -I tests/live_friends/run_pair.py --first-folder XEMU1 --second-folder XEMU2 --output DIR
        [--server-image IMAGE --server-volume VOLUME --server-setting NAME=VALUE ...]

Each xemu folder is one `xodk xemu setup` made (or a copy of one) whose console the service knows and whose hard disk
holds a user's account, a different user on each; the run works on copies in DIR, since a sign-in writes to the
console's disk. Two xemus need two free slots where runs are counted. The users' friends lists, mute lists and
leaderboard entries at the service change: give the run a service whose data may.

With --server-image the service is started in Docker in a network of its own, in which it sees each console at
another public address (tests/online_logon/pair_network.py), and stopped and removed at the end, its log kept in DIR.
Without it the titles ask --dns for the service's names.

The first console prints its user's id and gamertag before it is ready, and the second console's title gets both in a
file beside its executable: the user it asks to be a friend."""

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
from pair_network import PairNetwork, FIRST_SUBNET, run_docker  # noqa: E402

PREFIX = "live_friends: "
DONE_LINE = "live_friends: done"
READY_LINE = "pair: first ready"
FIRST_USER_LINE = re.compile(r"pair: first user ([0-9A-F]{16})")
FIRST_GAMERTAG_LINE = re.compile(r"pair: first gamertag ([^\r\n]+)")
PEER_FILE = "peer_user.txt"

results = []


def check(condition, what):
    results.append(bool(condition))
    print(f"friends_pair: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def tool(*arguments, seconds=60):
    result = subprocess.run([sys.executable, "-I", str(TOOL), *arguments], capture_output=True, text=True, timeout=seconds)
    return result.returncode, (result.stdout + result.stderr).strip()


def build_title(role, make_arguments, target):
    """Builds the title in a role and copies its folder to target; returns whether the build succeeded."""
    # A changed setting compiles nothing by itself: the title's one source is built again.
    (HERE / "main.cpp").touch()
    arguments = [f"LIVE_FRIENDS_ROLE={role}", *make_arguments]
    built = subprocess.run(["make", "-C", str(HERE), "-j8", *arguments], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print(f"friends_pair: the {role}'s build failed", built.stdout[-2000:], built.stderr[-2000:], flush=True)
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
        self.debugger = None
        self.started = False

    def start(self):
        self.started = True
        try:
            status = xemu_console.start(self.work)
        except RuntimeError as error:
            check(False, f"the {self.name}'s xemu starts ({error})")
            return False
        self.log = DebuggerLog(status["discoveryAddresses"][1])
        self.debugger = status["xodk.consoleAddress"]
        print(f"friends_pair: the {self.name} console's debugger is at {self.debugger}", flush=True)
        code, output = tool("deploy", str(self.title), "--name", "live_friends", "--console", status["xodk.consoleAddress"], "--ftp",
                            status["xodk.ftpAddress"], "--active-address", status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150", seconds=200)
        check(code == 0, f"the {self.name}'s title is deployed ({output.splitlines()[-1] if output else ''})")
        return code == 0

    def answers(self):
        """Whether the console's debugger answers: a title that stands still leaves it answering, a console that stopped does not."""
        if self.debugger is None:
            return False
        code, _ = tool("status", self.debugger, seconds=60)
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
    parser.add_argument("--first-folder", type=pathlib.Path, required=True, help="the xemu folder of the first console, with its user's account")
    parser.add_argument("--second-folder", type=pathlib.Path, required=True, help="the xemu folder of the second console, with another user's")
    parser.add_argument("--output", type=pathlib.Path, required=True, help="where the run's work folders and logs go")
    parser.add_argument("--dns", default="10.0.2.2", help="the service's DNS server as the consoles see it, without --server-image")
    parser.add_argument("--seconds", type=int, default=900, help="the longest the two consoles may take once both run")
    parser.add_argument("--server-image", help="start the service from this Docker image, and stop it at the end")
    parser.add_argument("--server-volume", help="the Docker volume with the service's data")
    parser.add_argument("--server-setting", action="append", default=[], metavar="NAME=VALUE", help="an environment setting of the service")
    parser.add_argument("--server-name", default="xodk-live-friends-server", help="the name of the service's container, and of its networks")
    parser.add_argument("--server-settle", type=float, default=6.0, help="seconds the service takes to come up")
    parser.add_argument("--watch-seconds", type=int, default=0,
                        help="in place of the checks, both consoles stay signed in this long and write what they see (LIVE_FRIENDS_WATCH_SECONDS)")
    parser.add_argument("--restart-service-after", type=int, default=0,
                        help="with --watch-seconds and --server-image: this many seconds after the second console started, the service's "
                             "container is stopped and, --service-outage seconds later, started again on the same data")
    parser.add_argument("--kill-service", action="store_true", help="the service is killed instead of stopped (--restart-service-after)")
    parser.add_argument("--service-outage", type=int, default=10, help="seconds the service stays stopped (--restart-service-after)")
    parser.add_argument("--make-setting", action="append", default=[], metavar="NAME=VALUE", help="a make variable for both builds of the title")
    parser.add_argument("--first-free-kb", type=int, default=0,
                        help="the first console keeps all of its memory but this many KB from its sign-in on (0: its memory is left alone)")
    arguments = parser.parse_args()

    arguments.output.mkdir(parents=True, exist_ok=True)
    dns = f"{FIRST_SUBNET}.1" if arguments.server_image else arguments.dns
    first_title = arguments.output / "first_title"
    second_title = arguments.output / "second_title"
    watch = [f"LIVE_FRIENDS_WATCH_SECONDS={arguments.watch_seconds}", *arguments.make_setting]
    first_settings = [f"LIVE_FRIENDS_DNS={dns}", f"LIVE_FRIENDS_FREE_KB={arguments.first_free_kb}", *watch]
    built = build_title("first", first_settings, first_title) and build_title("second", [f"LIVE_FRIENDS_DNS={dns}", *watch], second_title)
    check(built, "the title builds as the first and as the second console")
    if not built:
        print("friends_pair: done, 0 passed, 1 failed", flush=True)
        return 1

    first = Console("first", arguments.first_folder, first_title, arguments.output)
    second = Console("second", arguments.second_folder, second_title, arguments.output)
    network = None
    try:
        if arguments.server_image:
            network = PairNetwork(arguments.server_image, arguments.server_volume, arguments.server_setting, arguments.output / "relay.log",
                                  arguments.server_name)
            network.start(arguments.server_settle)
            print(f"friends_pair: the service answers at {network.address}", flush=True)
        ready = first.start() and wait_for([first], READY_LINE, 300)
        check(ready, "the first console signs in and watches its user's friends list")
        if not ready and first.started:
            print(f"friends_pair: the first console's debugger {'still answers' if first.answers() else 'does not answer: the console has stopped'}",
                  flush=True)
        user = FIRST_USER_LINE.search(first.text()) if ready else None
        gamertag = FIRST_GAMERTAG_LINE.search(first.text()) if ready else None
        check(user is not None and gamertag is not None, "the first console names its user")
        if user is not None and gamertag is not None:
            (second_title / PEER_FILE).write_text(f"{user.group(1)}\n{gamertag.group(1).strip()}\n")
            started = second.start()
            if started and arguments.restart_service_after > 0 and network is not None:
                time.sleep(arguments.restart_service_after)
                run_docker(["kill", network.name] if arguments.kill_service else ["stop", "-t", "2", network.name])
                print(f"friends_pair: the service was stopped at {time.strftime('%H:%M:%S')}", flush=True)
                time.sleep(arguments.service_outage)
                run_docker(["start", network.name])
                print(f"friends_pair: the service was started again at {time.strftime('%H:%M:%S')}", flush=True)
            finished = started and wait_for([first, second], DONE_LINE, arguments.seconds)
            check(finished, f"both consoles finish within {arguments.seconds} s")
            if not finished:
                for console in (first, second):
                    if DONE_LINE not in console.text():
                        print(f"friends_pair: the {console.name} console's debugger "
                              f"{'still answers' if console.answers() else 'does not answer: the console has stopped'}", flush=True)
    finally:
        second.stop()
        first.stop()
        if network is not None:
            network.stop(arguments.output / "server.log")
    first.report()
    second.report()
    failed = results.count(False)
    print(f"friends_pair: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
