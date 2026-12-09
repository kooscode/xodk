#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""xemu as a console for the tests, one per run: a work folder of its own (OXOS's kernel, a copy of a disk with
oxos_gdb, its ini and the launcher written onto it before the boot, the launcher as the disc), started by XODK's
`xodk xemu start` offscreen on free ports. Many runs can go at once: nothing is shared but the base files.

    python3 -I tests/common/xemu_console.py prepare WORK [--bios B] [--debugger XOS] [--launcher-iso ISO]
        [--launcher-xbe XBE] [--base-disk QCOW2] [--wait-in E:\\FOLDER] [--file LOCAL=X:\\PATH ...]
    python3 -I tests/common/xemu_console.py start WORK [--iso ISO --emulator-gdb] [--window]   (prints the status JSON)
    python3 -I tests/common/xemu_console.py stop WORK

The disk is written with OXOS's tools/xemu_screenshot.py write_files (as tests/xodk_dash does), run as it is; the
defaults are OXOS's release build and the SDK's XODK Dash in this tree (XODK_TEST_OXOS names another OXOS checkout)."""

import argparse
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

XODK = pathlib.Path(__file__).resolve().parents[2]
TOOL = XODK / "tools" / "xodk" / "xodk.py"
# OXOS's source tree (its kernels, debugger and test helpers): XODK_TEST_OXOS, else an OXOS checkout beside XODK's.
OXOS = pathlib.Path(os.environ.get("XODK_TEST_OXOS", XODK.parent / "OXOS"))
DASH = XODK / "build" / "sdk" / "xodk" / "tools" / "xodk_dash" / "build"
DEFAULTS = {
    "bios": OXOS / "build" / "kernel" / "release" / "bios.bin",
    "debugger": OXOS / "build" / "kernel" / "extensions" / "oxos_gdb" / "oxos_gdb.xos",
    "launcher_iso": DASH / "XODK_Dash" / "XODK_Dash.iso",
    "launcher_xbe": DASH / "xbox" / "default.xbe",
    "base_disk": OXOS / "third_party" / "xemu_dashboard" / "xemu_dashboard.qcow2",
}
XEMU = os.environ.get("XODK_XEMU", str(pathlib.Path.home() / ".local" / "bin" / "xemu"))

sys.path.insert(0, str(TOOL.parent))
import xodk  # noqa: E402  (XODK's own tool: the ini files it writes)


def prepare(work, bios, debugger, launcher_iso, launcher_xbe, base_disk, wait_in=None, extra_files=()):
    """The work folder as `xodk xemu setup` makes it, with the files written straight onto the disk copy."""
    work = pathlib.Path(work)
    work.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(bios, work / "bios.bin")
    shutil.copyfile(launcher_iso, work / "launcher.iso")
    shutil.copyfile(base_disk, work / "hdd.qcow2")
    ini = xodk.DEBUGGER_INI.format(wait="yes" if wait_in else "no", title_filter=xodk.title_filter(wait_in) if wait_in else "")
    texts = pathlib.Path(tempfile.mkdtemp(prefix="files_", dir=work))
    (texts / "oxos_gdb.ini").write_text(ini)
    (texts / "oxos_extensions.ini").write_text(xodk.EXTENSION_SECTION)
    files = [f"{debugger}=C:\\OXOS\\extensions\\oxos_gdb.xos", f"{texts / 'oxos_gdb.ini'}=C:\\OXOS\\extensions\\oxos_gdb.ini",
             f"{texts / 'oxos_extensions.ini'}=C:\\OXOS\\oxos_extensions.ini", f"{launcher_xbe}=C:\\OXOS\\apps\\xodk_dash.xbe",
             f"{launcher_xbe}=C:\\OXOS\\apps\\oxos_ftp.xbe", *extra_files]
    code = ("import sys; sys.path[:0] = [sys.argv[1] + '/tests', sys.argv[1] + '/tools']; "
            "from xemu_screenshot import write_files; write_files(sys.argv[2], sys.argv[3:])")
    subprocess.run([sys.executable, "-I", "-c", code, str(OXOS), str(work / "hdd.qcow2"), *files], check=True, timeout=120)
    shutil.rmtree(texts)


def start(work, iso=None, emulator_gdb=False, window=False):
    """Starts xemu on free ports; returns its status (the addresses, as run/status.json has them)."""
    command = [sys.executable, "-I", str(TOOL), "xemu", "start", str(work), "--xemu", XEMU, "--json", "--ftp-port", "0", "--gdb-port", "0", "--http-port", "0",
               "--launcher-discovery-port", "0", "--debugger-discovery-port", "0", "--ftp-passive-ports", "none"]
    if iso:
        command += ["--iso", str(iso)]
    if emulator_gdb:
        command += ["--emulator-gdb", "0"]
    if window:
        command.append("--window")
    result = subprocess.run(command, capture_output=True, text=True, timeout=180)
    if result.returncode != 0:
        raise RuntimeError(f"xemu did not start: {result.stdout}{result.stderr}")
    return json.loads(result.stdout.strip().split("\n")[-1])


def stop(work):
    subprocess.run([sys.executable, "-I", str(TOOL), "xemu", "stop", str(work)], capture_output=True, timeout=60)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest="command", required=True)
    prepare_parser = commands.add_parser("prepare")
    prepare_parser.add_argument("work")
    for name, default in DEFAULTS.items():
        prepare_parser.add_argument("--" + name.replace("_", "-"), default=str(default))
    prepare_parser.add_argument("--wait-in")
    prepare_parser.add_argument("--file", action="append", default=[], help="LOCAL=X:\\PATH: another file on the disk")
    start_parser = commands.add_parser("start")
    start_parser.add_argument("work")
    start_parser.add_argument("--iso")
    start_parser.add_argument("--emulator-gdb", action="store_true")
    start_parser.add_argument("--window", action="store_true")
    stop_parser = commands.add_parser("stop")
    stop_parser.add_argument("work")
    arguments = parser.parse_args()
    if arguments.command == "prepare":
        prepare(arguments.work, arguments.bios, arguments.debugger, arguments.launcher_iso, arguments.launcher_xbe, arguments.base_disk,
                arguments.wait_in, arguments.file)
    elif arguments.command == "start":
        print(json.dumps(start(arguments.work, arguments.iso, arguments.emulator_gdb, arguments.window)))
    else:
        stop(arguments.work)


if __name__ == "__main__":
    main()
