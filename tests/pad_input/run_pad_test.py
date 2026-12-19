#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The pad input test in xemu: xemu as a console (tests/common/xemu_console.py, offscreen, so `xodk xemu start` makes
its virtual pad by default), the test title sent with `xodk deploy --no-wait`, then driven through `xodk pad` as an
agent would: `press A`, `stick LEFT 1 0`, then `play drive.pad`. The title's debug output is read from the debugger's
log (OXOS-LOG on its forwarded discovery port) until "pad_input: done"; its PASS and FAIL lines, printed indented, count
as one check of this script, which prints "pad_xemu: PASS/FAIL ..." and "pad_xemu: done, N passed, M failed".
Needs Linux with /dev/uinput writable (`xodk pad` says how otherwise).

    python3 -I tests/pad_input/run_pad_test.py [--make-argument ARG ...] [--bios B --debugger XOS ...]
The prepare options name OXOS's files (default OXOS's release build; tests/common/xemu_console.py)."""

import argparse
import json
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

results = []


def check(condition, what):
    results.append(condition)
    print(f"pad_xemu: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def tool(*arguments, seconds=60):
    result = subprocess.run([sys.executable, "-I", str(TOOL), *arguments], capture_output=True, text=True, timeout=seconds)
    return result.returncode, (result.stdout + result.stderr).strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--make-argument", action="append", default=[], help="another argument for the title's make, repeatable")
    for name, default in xemu_console.DEFAULTS.items():
        parser.add_argument("--" + name.replace("_", "-"), default=str(default))
    arguments = parser.parse_args()
    built = subprocess.run(["make", "-C", str(HERE), "-j8", *arguments.make_argument], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print("pad_xemu: FAIL the build", built.stdout[-2000:], built.stderr[-2000:], flush=True)
        return 1
    xbox_dir = subprocess.run(["make", "-s", "-C", str(HERE), "print-xbox-dir", *arguments.make_argument], capture_output=True, text=True,
                              timeout=120).stdout.strip().splitlines()[-1]
    work = pathlib.Path(tempfile.mkdtemp(prefix="xodk_pad_input_"))
    log = None
    try:
        xemu_console.prepare(work, arguments.bios, arguments.debugger, arguments.launcher_xbe, arguments.base_disk)
        status = xemu_console.start(work)
        check("padSocket" in status, "xemu started offscreen makes its virtual pad by default")
        log = DebuggerLog(status["discoveryAddresses"][1])
        code, output = tool("deploy", xbox_dir, "--name", "pad_input", "--console", status["xodk.consoleAddress"], "--ftp", status["xodk.ftpAddress"],
                            "--active-address", status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150", seconds=200)
        check(code == 0, f"deploy ({output.splitlines()[-1] if output else ''})")
        ready = log.wait_for("pad_input: ready", 90)
        check(ready, "the title opened the pad as a gamepad: " + "; ".join(log.lines("pad_input: ready")))
        if ready:
            for command in (["press", "A"], ["stick", "LEFT", "1", "0"], ["play", str(HERE / "drive.pad")]):
                code, output = tool("pad", "--xemu", str(work), *command)
                check(code == 0, f"xodk pad {' '.join(command)}" + (f": {output}" if output else ""))
            code, output = tool("pad", "--xemu", str(work), "state")
            check(code == 0 and json.loads(output) == {"buttons": [], "dpad": [], "axes": {}, "plugged": True}, f"xodk pad state after release: {output}")
            done = log.wait_for("pad_input: done", 30)
            check(done, "the title's checks ended" + (f" ({log.dropped} bytes of the log lost)" if log.dropped and not done else ""))
            if not done:
                print(tool("status", status["xodk.consoleAddress"])[1], flush=True)
            print("\n".join("    " + line for line in log.lines("pad_input: ")), flush=True)
            check(done and not log.lines("pad_input: FAIL") and bool(log.lines("pad_input: PASS")), "the title saw every control")
    finally:
        if log:
            log.stop()
        xemu_console.stop(work)
        stopped = not (work / "run" / "pad.sock").exists() and not (work / "run" / "pad.pid").exists()
        check(stopped, "xemu stop removed the virtual pad")
        subprocess.run(["rm", "-rf", str(work)], timeout=60)
    failed = results.count(False)
    print(f"pad_xemu: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
