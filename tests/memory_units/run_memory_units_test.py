#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The memory unit test in xemu: xemu runs as a console (tests/common/xemu_console.py, offscreen), a unit image made by
make_unit_image.py is plugged into front port 2 over QMP as a USB mass-storage device (as xemu plugs in its own memory
units, the same device on a controller's hub), and the test title is sent with `xodk deploy --no-wait`. The title's debug
output is read from the debugger's log until "memory_units: done"; its PASS and FAIL lines, printed indented, count as
one check of this script, which prints "memory_units_xemu: PASS/FAIL ..." and "memory_units_xemu: done, N passed, M failed".
The unit's controller slot (A or B) is not seen here: that needs a unit in a real controller.

    python3 -I tests/memory_units/run_memory_units_test.py [--make-argument ARG ...] [--bios B --debugger XOS ...]
The prepare options name OXOS's files (default OXOS's release build; tests/common/xemu_console.py)."""

import argparse
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
XODK = HERE.parent.parent
TOOL = XODK / "tools" / "xodk" / "xodk.py"
sys.path.insert(0, str(XODK / "tests" / "common"))
import xemu_console  # noqa: E402
from debugger_log import DebuggerLog  # noqa: E402
sys.path.insert(0, str(TOOL.parent))
import xodk  # noqa: E402  (XODK's own tool: its QMP helper)

# Front port 2 in xemu: port 4 of the hub xemu keeps on the controller's root port 1.
FRONT_PORT_2 = "1.4"
results = []


def check(condition, what):
    results.append(condition)
    print(f"memory_units_xemu: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--make-argument", action="append", default=[], help="another argument for the title's make, repeatable")
    for name, default in xemu_console.DEFAULTS.items():
        parser.add_argument("--" + name.replace("_", "-"), default=str(default))
    arguments = parser.parse_args()
    built = subprocess.run(["make", "-C", str(HERE), "-j8", *arguments.make_argument], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print("memory_units_xemu: FAIL the build", built.stdout[-2000:], built.stderr[-2000:], flush=True)
        return 1
    xbox_dir = subprocess.run(["make", "-s", "-C", str(HERE), "print-xbox-dir", *arguments.make_argument], capture_output=True, text=True,
                              timeout=120).stdout.strip().splitlines()[-1]
    work = pathlib.Path(tempfile.mkdtemp(prefix="xodk_memory_units_"))
    log = None
    try:
        image = work / "memory_unit.img"
        subprocess.run([sys.executable, "-I", str(HERE / "make_unit_image.py"), str(image)], check=True, timeout=60)
        xemu_console.prepare(work, arguments.bios, arguments.debugger, arguments.launcher_iso, arguments.launcher_xbe, arguments.base_disk)
        status = xemu_console.start(work)
        # xemu's hub exists only once the machine runs: the unit is plugged in then, as xemu plugs in its own.
        answers = xodk.qmp_commands(str(work / "run" / "qmp.sock"), [f"drive_add 0 if=none,id=memory_unit,format=raw,file={image}",
                                                                      f"device_add usb-storage,drive=memory_unit,port={FRONT_PORT_2}"])
        check(not any("rror" in answer for answer in answers), f"the unit plugged in over QMP ({' / '.join(a.strip() for a in answers)})")
        log = DebuggerLog(status["discoveryAddresses"][1])
        result = subprocess.run([sys.executable, "-I", str(TOOL), "deploy", xbox_dir, "--name", "memory_units", "--console", status["xodk.consoleAddress"],
                                 "--ftp", status["xodk.ftpAddress"], "--active-address", status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150"],
                                capture_output=True, text=True, timeout=200)
        output = (result.stdout + result.stderr).strip()
        check(result.returncode == 0, f"deploy ({output.splitlines()[-1] if output else ''})")
        done = log.wait_for("memory_units: done", 120)
        check(done, "the title's checks ended" + (f" ({log.dropped} bytes of the log lost)" if log.dropped and not done else ""))
        print("\n".join("    " + line for line in log.lines("memory_units: ")), flush=True)
        check(done and not log.lines("memory_units: FAIL") and not log.lines("memory_units: SKIP") and bool(log.lines("memory_units: PASS")),
              "the title's checks passed, none skipped")
    finally:
        if log:
            log.stop()
        xemu_console.stop(work)
        subprocess.run(["rm", "-rf", str(work)], timeout=60)
    failed = results.count(False)
    print(f"memory_units_xemu: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
