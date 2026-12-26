#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Screenshots of every sample in xemu on OXOS, for checking a release by eye: each sample of the SDK's samples/ is
built (make iso), booted in an offscreen xemu of its own (tests/common/xemu_console.py: no window on the desktop) and
photographed through the debugger with `xodk screenshot` after it has run a while. A screenshot that is black fails (a
title can run at full speed with nothing on screen: the video output can be off, which no register test sees). The
screenshots and a contact sheet (index.html) go into the output folder.

    python3 -I tools/sample_screenshots.py [--sdk DIR] [--bios BIOS] [--out DIR] [--wait SECONDS] [--jobs N] [SAMPLE ...]

SAMPLE names a sample (gpu_mesh) or a section (graphics_gpu); none means all of them. Up to --jobs xemus run at once,
each on free ports with its own copy of the disk; the samples photographed again after pad presses run after the
others, one at a time, each driven through its own xemu's virtual pad (`xodk pad`, Linux uinput). OXOS's checkout is
XODK_TEST_OXOS, else the one beside XODK's; the kernel is its release build, with its debugger. Needs ffmpeg (the
brightness check)."""

import argparse
import concurrent.futures
import html
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

XODK = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(XODK / "tests" / "common"))
import xemu_console  # noqa: E402  (xemu as a console: the work folder, the start on free ports, the stop)

# Samples that show nothing on purpose, and why.
BLACK_ON_PURPOSE = {
    "led": "it only drives the front panel LED",
}
# Samples photographed again after a button press (the button, the seconds to wait after it), and the name the second
# picture takes: ui_stress in its other layout width (X switches between 854 and 640 units), so a fitting bug at either
# width shows on the contact sheet.
MORE_SHOTS = {
    "ui_stress": ("X", 3, "other_width"),
}

# The brightest pixel's luma (0-255) below which a screenshot counts as black; video black is 16.
BLACK_LUMA = 24
# How long a button of the virtual pad is held, in seconds: shorter presses are sometimes lost in xemu.
PRESS_SECONDS = 0.3


def find_samples(samples_folder, wanted):
    """[(section, name, folder)] of the samples with a Makefile, in order, limited to the names or sections wanted."""
    found = []
    for makefile in sorted(samples_folder.glob("*/*/Makefile")):
        folder = makefile.parent
        section = folder.parent.name
        if not wanted or folder.name in wanted or section in wanted:
            found.append((section, folder.name, folder))
    return found


def build_iso(folder):
    """The sample's ISO, built now; None when the build fails."""
    result = subprocess.run(["make", "-C", str(folder), "iso"], capture_output=True, text=True, timeout=900)
    if result.returncode != 0:
        print(result.stdout[-2000:] + result.stderr[-2000:], file=sys.stderr)
        return None
    isos = sorted((folder / "build").glob("*/*.iso"), key=lambda path: path.stat().st_mtime)
    return isos[-1] if isos else None


def run_tool(*arguments, seconds=60):
    """Runs the xodk tool; True when it succeeded within the time."""
    try:
        result = subprocess.run([sys.executable, "-I", str(xemu_console.TOOL), *arguments], capture_output=True, text=True, timeout=seconds)
    except subprocess.TimeoutExpired:
        return False
    return result.returncode == 0


def take_screenshot(bios, iso, wait, picture, more=None):
    """Boots the ISO in an offscreen xemu of its own and saves the screenshot taken after wait seconds as picture, and
    with more (button, seconds, suffix) a second one after that press as picture's name and _suffix; False when the first
    is missing."""
    work = pathlib.Path(tempfile.mkdtemp(prefix="xodk_sample_screenshots_"))
    try:
        defaults = xemu_console.DEFAULTS
        xemu_console.prepare(work, bios, defaults["debugger"], defaults["launcher_xbe"], defaults["base_disk"])
        console = xemu_console.start(work, iso=iso)["xodk.consoleAddress"]
        time.sleep(wait)
        if not run_tool("screenshot", console, str(picture)):
            return False
        if more:
            button, seconds, suffix = more
            if run_tool("pad", "--xemu", str(work), "press", button, str(PRESS_SECONDS)):
                time.sleep(seconds)
                run_tool("screenshot", console, str(picture.with_name(f"{picture.stem}_{suffix}.png")))
        return picture.exists()
    except (OSError, RuntimeError, KeyError, subprocess.SubprocessError) as error:
        print(f"sample_screenshots: {picture.stem}: {error}", file=sys.stderr)
        return False
    finally:
        try:
            xemu_console.stop(work)
        except (OSError, subprocess.SubprocessError) as error:
            print(f"sample_screenshots: {picture.stem}: xemu did not stop: {error}", file=sys.stderr)
        shutil.rmtree(work, ignore_errors=True)


def brightest_luma(picture):
    """The brightest pixel's luma in the screenshot, or None when ffmpeg cannot read it."""
    command = ["ffmpeg", "-hide_banner", "-nostats", "-i", str(picture), "-vf", "signalstats,metadata=print:key=lavfi.signalstats.YMAX",
               "-f", "null", "-"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=60)
    match = re.search(r"lavfi\.signalstats\.YMAX=(\d+)", result.stderr)
    return int(match.group(1)) if match else None


def check_sample(sample, bios, wait, out):
    """Builds, boots and photographs one sample; its result (section, name, verdict, note)."""
    section, name, folder = sample
    picture = out / f"{section}_{name}.png"
    picture.unlink(missing_ok=True)
    iso = build_iso(folder)
    if iso is None:
        verdict, note = "FAIL", "the build failed"
    elif not take_screenshot(bios, iso, wait, picture, MORE_SHOTS.get(name)):
        verdict, note = "FAIL", "no screenshot (xemu did not start, or the debugger did not answer)"
    else:
        luma = brightest_luma(picture)
        if luma is None:
            verdict, note = "FAIL", "ffmpeg could not read the screenshot"
        elif luma >= BLACK_LUMA:
            verdict, note = "PASS", f"brightest luma {luma}"
        elif name in BLACK_ON_PURPOSE:
            verdict, note = "PASS", f"black on purpose: {BLACK_ON_PURPOSE[name]}"
        else:
            verdict, note = "FAIL", f"black screen (brightest luma {luma})"
    print(f"sample_screenshots: {verdict} {section}/{name}: {note}", flush=True)
    return section, name, verdict, note


def write_contact_sheet(out, results):
    """index.html: each sample's screenshot with its result, failures first."""
    rows = []
    for section, name, verdict, note in sorted(results, key=lambda result: (result[2] == "PASS", result[0], result[1])):
        image = f'<img src="{html.escape(section)}_{html.escape(name)}.png" width="320">' if (out / f"{section}_{name}.png").exists() else ""
        if name in MORE_SHOTS and (out / f"{section}_{name}_{MORE_SHOTS[name][2]}.png").exists():
            image += f' <img src="{html.escape(section)}_{html.escape(name)}_{MORE_SHOTS[name][2]}.png" width="320">'
        rows.append(f"<tr><td>{image}</td><td><b>{html.escape(name)}</b><br>{html.escape(section)}<br>"
                    f"<b>{html.escape(verdict)}</b><br>{html.escape(note)}</td></tr>")
    page = ("<!doctype html><meta charset=utf-8><title>XODK sample screenshots</title>"
            "<style>body{font-family:sans-serif}td{padding:6px;vertical-align:top}</style>"
            "<h1>XODK sample screenshots</h1><table>" + "".join(rows) + "</table>")
    (out / "index.html").write_text(page)


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("samples", nargs="*", help="sample or section names (default: all)")
    parser.add_argument("--sdk", type=pathlib.Path, default=XODK / "build" / "sdk" / "xodk", help="the SDK whose samples/ are run")
    parser.add_argument("--bios", type=pathlib.Path, default=xemu_console.DEFAULTS["bios"], help="the kernel")
    parser.add_argument("--out", type=pathlib.Path, default=XODK / "build" / "sample_screenshots", help="where the screenshots go")
    parser.add_argument("--wait", type=int, default=20, help="seconds each sample runs before its screenshot")
    parser.add_argument("--jobs", type=int, default=4, help="xemus at once")
    arguments = parser.parse_args()

    for needed, what in ((arguments.bios, "the kernel (--bios)"), (xemu_console.DEFAULTS["debugger"], "OXOS's debugger (set XODK_TEST_OXOS)"),
                         (xemu_console.DEFAULTS["launcher_xbe"], "XODK Dash (make dash)")):
        if not pathlib.Path(needed).exists():
            sys.exit(f"sample_screenshots: {what} is missing: {needed}")
    if shutil.which("ffmpeg") is None:
        sys.exit("sample_screenshots: ffmpeg is needed for the brightness check")
    samples = find_samples(arguments.sdk / "samples", set(arguments.samples))
    if not samples:
        sys.exit(f"sample_screenshots: no samples found in {arguments.sdk / 'samples'}")
    out = arguments.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    bios = arguments.bios.resolve()

    def check(sample):
        return check_sample(sample, bios, arguments.wait, out)

    # The samples a pad drives run alone, after the others: no other xemu of this run is up while a button is pressed.
    with concurrent.futures.ThreadPoolExecutor(max(1, arguments.jobs)) as pool:
        results = list(pool.map(check, [sample for sample in samples if sample[1] not in MORE_SHOTS]))
    results += [check(sample) for sample in samples if sample[1] in MORE_SHOTS]

    write_contact_sheet(out, results)
    failed = sum(1 for result in results if result[2] != "PASS")
    print(f"sample_screenshots: done, {failed} failed of {len(results)}; contact sheet {out / 'index.html'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
