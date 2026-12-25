#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The Live sign-in test in xemu against an online service on this PC: builds the title, checks that its XBE carries the
title's version, starts a copy of an xemu folder offscreen on free ports (`xodk xemu start`), sends the title with
`xodk deploy --no-wait` and reads its debug output from the debugger's log until "live_signin: done". The title's PASS
and FAIL lines, printed indented, count as one check of this script, which prints "live_xemu: PASS/FAIL ..." and
"live_xemu: done, N passed, M failed".

    python3 -I tests/live_signin/run_in_xemu.py --folder XEMU --output DIR [--dns 10.0.2.2]
        [--server-image IMAGE --server-volume VOLUME --server-setting NAME=VALUE ...]

--folder is an xemu folder `xodk xemu setup` made (or a copy of one) whose console the service knows and whose hard
disk holds a user's account; the run works on a copy of it in DIR, since a sign-in writes to the console's disk.
--dns is the DNS server that answers the names of the service's servers, as the emulated console sees it (xemu's guest
sees this PC as 10.0.2.2, the default); an empty --dns leaves the console's own DNS servers, as a title signs in: the
folder's saved network settings then name the service's DNS server. With --server-image the service is started in
Docker first, its UDP ports 53, 88 and 3074 on --server-address only (127.0.0.1), told that consoles reach it at
--server-seen-at, and stopped and removed at the end, its log kept in DIR."""

import argparse
import pathlib
import shutil
import struct
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
XODK = HERE.parent.parent
TOOL = XODK / "tools" / "xodk" / "xodk.py"
sys.path.insert(0, str(XODK / "tests" / "common"))
import xemu_console  # noqa: E402
from debugger_log import DebuggerLog  # noqa: E402

DONE_LINE = "live_signin: done"
# The certificate of an XBE: the image's base address and the certificate's address in the header, the title's
# version in the certificate.
XBE_BASE_ADDRESS_OFFSET = 0x104
XBE_CERTIFICATE_ADDRESS_OFFSET = 0x118
CERTIFICATE_VERSION_OFFSET = 0xAC

results = []


def check(condition, what):
    results.append(bool(condition))
    print(f"live_xemu: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def tool(*arguments, seconds=60):
    result = subprocess.run([sys.executable, "-I", str(TOOL), *arguments], capture_output=True, text=True, timeout=seconds)
    return result.returncode, (result.stdout + result.stderr).strip()


def read_title_version(xbe):
    """The version in the certificate of an XBE file."""
    image = xbe.read_bytes()
    base, = struct.unpack_from("<I", image, XBE_BASE_ADDRESS_OFFSET)
    certificate, = struct.unpack_from("<I", image, XBE_CERTIFICATE_ADDRESS_OFFSET)
    version, = struct.unpack_from("<I", image, certificate - base + CERTIFICATE_VERSION_OFFSET)
    return version


def make_setting(name):
    """The value the title's Makefile gives a setting."""
    for line in (HERE / "Makefile").read_text().splitlines():
        words = line.split(":=")
        if len(words) == 2 and words[0].strip() == name:
            return words[1].strip()
    return None


def start_server(arguments):
    """Starts the service's container; raises when one of its name is there already or it does not start."""
    listed = subprocess.run(["docker", "ps", "-a", "--filter", f"name=^{arguments.server_name}$", "--format", "{{.Names}}"], capture_output=True,
                            text=True, timeout=60)
    if listed.stdout.strip():
        raise RuntimeError(f"a container named {arguments.server_name} exists already")
    address = arguments.server_address
    command = ["docker", "run", "-d", "--name", arguments.server_name, "-p", f"{address}:53:53/udp", "-p", f"{address}:88:88/udp", "-p",
               f"{address}:3074:3074/udp", "-e", f"HOST_IP={arguments.server_seen_at}"]
    if arguments.server_volume:
        command += ["-v", f"{arguments.server_volume}:/data"]
    for setting in arguments.server_setting:
        command += ["-e", setting]
    started = subprocess.run(command + [arguments.server_image], capture_output=True, text=True, timeout=120)
    if started.returncode != 0:
        subprocess.run(["docker", "rm", "-f", arguments.server_name], capture_output=True, timeout=60)
        raise RuntimeError(f"the service did not start: {started.stderr[-400:]}")
    time.sleep(arguments.server_settle)


def stop_server(arguments):
    logged = subprocess.run(["docker", "logs", arguments.server_name], capture_output=True, text=True, timeout=60)
    (arguments.output / "server.log").write_text(logged.stdout + logged.stderr)
    subprocess.run(["docker", "stop", "-t", "5", arguments.server_name], capture_output=True, timeout=60)
    subprocess.run(["docker", "rm", arguments.server_name], capture_output=True, timeout=60)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--folder", type=pathlib.Path, required=True, help="the xemu folder with the console and its user's account")
    parser.add_argument("--output", type=pathlib.Path, required=True, help="where the run's work folder and logs go")
    parser.add_argument("--dns", default="10.0.2.2", help="the service's DNS server as the console sees it; empty: the console's own")
    parser.add_argument("--seconds", type=int, default=420, help="the longest the title may take")
    parser.add_argument("--make-argument", action="append", default=[], help="another argument for the title's make, repeatable")
    parser.add_argument("--server-image", help="start the service from this Docker image, and stop it at the end")
    parser.add_argument("--server-volume", help="the Docker volume with the service's data")
    parser.add_argument("--server-setting", action="append", default=[], metavar="NAME=VALUE", help="an environment setting of the service")
    parser.add_argument("--server-name", default="xodk-live-signin-server", help="the name of the service's container")
    parser.add_argument("--server-address", default="127.0.0.1", help="the address of this PC the service's ports are on")
    parser.add_argument("--server-seen-at", default="10.0.2.2", help="the address the console reaches the service at")
    parser.add_argument("--server-settle", type=float, default=6.0, help="seconds the service takes to come up")
    arguments = parser.parse_args()

    make_arguments = [f"LIVE_SIGNIN_DNS={arguments.dns}", *arguments.make_argument]
    # A changed setting compiles nothing by itself: the title's one source is built again.
    (HERE / "main.cpp").touch()
    built = subprocess.run(["make", "-C", str(HERE), "-j8", *make_arguments], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print("live_xemu: FAIL the build", built.stdout[-2000:], built.stderr[-2000:], flush=True)
        return 1
    xbox_dir = pathlib.Path(subprocess.run(["make", "-s", "-C", str(HERE), "print-xbox-dir", *make_arguments], capture_output=True, text=True,
                                           timeout=120).stdout.strip().splitlines()[-1])
    wanted_version = int(make_setting("XODK_TITLE_VERSION"), 0)
    version = read_title_version(xbox_dir / "default.xbe")
    check(version == wanted_version, f"the XBE's certificate carries the title's version ({version}, XODK_TITLE_VERSION is {wanted_version})")

    arguments.output.mkdir(parents=True, exist_ok=True)
    work = arguments.output / "xemu"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir()
    for name in ("bios.bin", "hdd.qcow2", "eeprom.bin"):
        shutil.copyfile(arguments.folder / name, work / name)

    log = None
    server_started = False
    xemu_started = False
    try:
        if arguments.server_image:
            start_server(arguments)
            server_started = True
        status = xemu_console.start(work)
        xemu_started = True
        log = DebuggerLog(status["discoveryAddresses"][1])
        code, output = tool("deploy", str(xbox_dir), "--name", "live_signin", "--console", status["xodk.consoleAddress"], "--ftp",
                            status["xodk.ftpAddress"], "--active-address", status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150", seconds=200)
        check(code == 0, f"deploy ({output.splitlines()[-1] if output else ''})")
        done = code == 0 and log.wait_for(DONE_LINE, arguments.seconds)
        check(done, "the title's checks ended" + (f" ({log.dropped} bytes of the log lost)" if log.dropped else ""))
        if not done:
            print(tool("status", status["xodk.consoleAddress"])[1], flush=True)
        print("\n".join("    " + line for line in log.lines("live_signin: ")), flush=True)
        check(done and not log.lines("live_signin: FAIL") and bool(log.lines("live_signin: PASS")),
              "every check of the title passed: " + "; ".join(log.lines(DONE_LINE)))
    finally:
        if log:
            log.stop()
            with log.lock:
                (arguments.output / "title.log").write_bytes(log.text)
        if xemu_started:
            xemu_console.stop(work)
        if server_started:
            stop_server(arguments)
    failed = results.count(False)
    print(f"live_xemu: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
