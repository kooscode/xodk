#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The previous title frame test in xemu: xemu runs as a console (tests/common/xemu_console.py, offscreen), the test
title is sent with `xodk deploy --no-wait`, and its debug output is read from the debugger's log over its four runs.
While the third run (a launcher that sets no video mode) stays, a screenshot through the debugger says what the screen
shows: the pattern the second run left, or something else. The title's PASS and FAIL lines, printed indented, count as
one check of this script, which prints "previous_title_frame_xemu: PASS/FAIL ..." and
"previous_title_frame_xemu: done, N passed, M failed".

    python3 -I tests/previous_title_frame/run_in_xemu.py [--keep-screenshot OUT.png] [--bios B --debugger XOS ...]
The prepare options name OXOS's files (default OXOS's release build; tests/common/xemu_console.py)."""

import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
XODK = HERE.parent.parent
TOOL = XODK / "tools" / "xodk" / "xodk.py"
sys.path.insert(0, str(XODK / "tests" / "common"))
import xemu_console  # noqa: E402
from debugger_log import DebuggerLog  # noqa: E402

WIDTH = 640
HEIGHT = 480
results = []


def check(condition, what):
    results.append(condition)
    print(f"previous_title_frame_xemu: {'PASS' if condition else 'FAIL'} {what}", flush=True)


def inverted_pattern(x, y):
    """The colour (red, green, blue) the second run draws at x, y (main.cpp, PatternAt with inverted)."""
    color = ~((x * 0x010203) ^ (y << 8)) & 0x00FFFFFF
    return (color >> 16) & 0xFF, (color >> 8) & 0xFF, color & 0xFF


def describe_screenshot(path):
    """Whether the screenshot is the second run's pattern, and what it is otherwise."""
    from PIL import Image  # Pillow, as the tool's own picture checks use it
    picture = Image.open(path).convert("RGB")
    if picture.size != (WIDTH, HEIGHT):
        return False, f"{picture.size[0]} x {picture.size[1]}"
    points = [(x, y) for y in range(0, HEIGHT, 7) for x in range(0, WIDTH, 5)]
    different = sum(picture.getpixel(point) != inverted_pattern(*point) for point in points)
    black = sum(picture.getpixel(point) == (0, 0, 0) for point in points)
    return different == 0, f"{different} of {len(points)} sampled pixels differ from the pattern, {black} are black"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--keep-screenshot", help="where to copy the screenshot taken while the launcher stays")
    for name, default in xemu_console.DEFAULTS.items():
        parser.add_argument("--" + name.replace("_", "-"), default=str(default))
    arguments = parser.parse_args()
    built = subprocess.run(["make", "-C", str(HERE), f"-j{os.cpu_count()}"], capture_output=True, text=True, timeout=900)
    if built.returncode != 0:
        print("previous_title_frame_xemu: FAIL the build", built.stdout[-2000:], built.stderr[-2000:], flush=True)
        return 1
    xbox_dir = subprocess.run(["make", "-s", "-C", str(HERE), "print-xbox-dir"], capture_output=True, text=True,
                              timeout=120).stdout.strip().splitlines()[-1]
    work = pathlib.Path(tempfile.mkdtemp(prefix="xodk_previous_title_frame_"))
    log = None
    try:
        xemu_console.prepare(work, arguments.bios, arguments.debugger, arguments.launcher_xbe, arguments.base_disk)
        status = xemu_console.start(work)
        log = DebuggerLog(status["discoveryAddresses"][1])
        result = subprocess.run([sys.executable, "-I", str(TOOL), "deploy", xbox_dir, "--name", "previous_title_frame", "--console",
                                 status["xodk.consoleAddress"], "--ftp", status["xodk.ftpAddress"], "--active-address",
                                 status["xodk.ftpActiveAddress"], "--no-wait", "--timeout", "150"], capture_output=True, text=True, timeout=200)
        output = (result.stdout + result.stderr).strip()
        check(result.returncode == 0, f"deploy ({output.splitlines()[-1] if output else ''})")
        staying = log.wait_for("previous_title_frame: launcher staying", 120)
        check(staying, "the launcher run was reached")
        if staying:
            screenshot = work / "launcher.png"
            taken = subprocess.run([sys.executable, "-I", str(TOOL), "screenshot", status["xodk.consoleAddress"], str(screenshot)],
                                   capture_output=True, text=True, timeout=60)
            if taken.returncode == 0:
                shows, detail = describe_screenshot(screenshot)
                check(shows, f"the screen shows the second run's pattern while the launcher stays ({detail})")
                if arguments.keep_screenshot:
                    shutil.copyfile(screenshot, arguments.keep_screenshot)
            else:
                check(False, f"a screenshot while the launcher stays ({(taken.stdout + taken.stderr).strip()[-300:]})")
        done = log.wait_for("previous_title_frame: done", 120)
        check(done, "the title's checks ended" + (f" ({log.dropped} bytes of the log lost)" if log.dropped and not done else ""))
        print("\n".join("    " + line for line in log.lines("previous_title_frame: ")), flush=True)
        check(done and not log.lines("previous_title_frame: FAIL") and bool(log.lines("previous_title_frame: PASS")), "the title's checks passed")
    finally:
        if log:
            log.stop()
        xemu_console.stop(work)
        subprocess.run(["rm", "-rf", str(work)], timeout=60)
    failed = results.count(False)
    print(f"previous_title_frame_xemu: done, {len(results) - failed} passed, {failed} failed", flush=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
