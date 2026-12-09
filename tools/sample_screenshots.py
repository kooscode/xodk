#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Screenshots of every sample in xemu on OXOS, for checking a release by eye: each sample of the SDK's samples/ is
built (make iso), booted in an xemu window with OXOS's tools/xemu_screenshot.py and photographed after it has run a
while. A screenshot that is black fails (a title can run at full speed with nothing on screen: the video output can be
off, which no register test sees). The screenshots and a contact sheet (index.html) go into the output folder.

    python3 -I tools/sample_screenshots.py [--sdk DIR] [--bios BIOS] [--out DIR] [--wait SECONDS] [SAMPLE ...]

SAMPLE names a sample (gpu_mesh) or a section (graphics_gpu); none means all of them. xemu runs with a window (it takes
no screenshots offscreen), one at a time: xemu_screenshot.py finds xemu's window by its title. OXOS's checkout is
XODK_TEST_OXOS, else the one beside XODK's; the kernel is its release build. Needs ffmpeg (the brightness check)."""

import argparse
import html
import os
import pathlib
import re
import shutil
import subprocess
import sys

XODK = pathlib.Path(__file__).resolve().parents[1]
OXOS = pathlib.Path(os.environ.get("XODK_TEST_OXOS", XODK.parent / "OXOS"))
SCREENSHOT_TOOL = OXOS / "tools" / "xemu_screenshot.py"

# Samples that show nothing on purpose, and why.
BLACK_ON_PURPOSE = {
    "led": "it only drives the front panel LED",
}
# The brightest pixel's luma (0-255) below which a screenshot counts as black; video black is 16.
BLACK_LUMA = 24
# The rows of xemu's menu bar at the top of each screenshot, left out of the brightness check.
MENU_BAR_ROWS = 24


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


def take_screenshot(bios, iso, wait, picture):
    """Boots the ISO and saves the screenshot taken after wait seconds as picture; False when there is none."""
    stem = picture.with_suffix("")
    command = [sys.executable, "-I", str(SCREENSHOT_TOOL), str(bios), str(stem), "--iso", str(iso), "--steps", f"wait:{wait},shot"]
    try:
        subprocess.run(command, capture_output=True, text=True, timeout=wait + 180, cwd=str(picture.parent))
    except subprocess.TimeoutExpired:
        return False
    taken = stem.parent / (stem.name + "_1.png")
    if not taken.exists():
        return False
    taken.replace(picture)
    return True


def brightest_luma(picture):
    """The brightest pixel's luma in the screenshot below xemu's menu bar, or None when ffmpeg cannot read it."""
    command = ["ffmpeg", "-hide_banner", "-nostats", "-i", str(picture), "-vf",
               f"crop=iw:ih-{MENU_BAR_ROWS}:0:{MENU_BAR_ROWS},signalstats,metadata=print:key=lavfi.signalstats.YMAX",
               "-f", "null", "-"]
    result = subprocess.run(command, capture_output=True, text=True, timeout=60)
    match = re.search(r"lavfi\.signalstats\.YMAX=(\d+)", result.stderr)
    return int(match.group(1)) if match else None


def write_contact_sheet(out, results):
    """index.html: each sample's screenshot with its result, failures first."""
    rows = []
    for section, name, verdict, note in sorted(results, key=lambda result: (result[2] == "PASS", result[0], result[1])):
        image = f'<img src="{html.escape(section)}_{html.escape(name)}.png" width="320">' if (out / f"{section}_{name}.png").exists() else ""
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
    parser.add_argument("--bios", type=pathlib.Path, default=OXOS / "build" / "kernel" / "release" / "bios.bin", help="the kernel")
    parser.add_argument("--out", type=pathlib.Path, default=XODK / "build" / "sample_screenshots", help="where the screenshots go")
    parser.add_argument("--wait", type=int, default=20, help="seconds each sample runs before its screenshot")
    arguments = parser.parse_args()

    for needed, what in ((SCREENSHOT_TOOL, "OXOS's screenshot tool (set XODK_TEST_OXOS)"), (arguments.bios, "the kernel (--bios)")):
        if not needed.exists():
            sys.exit(f"sample_screenshots: {what} is missing: {needed}")
    if shutil.which("ffmpeg") is None:
        sys.exit("sample_screenshots: ffmpeg is needed for the brightness check")
    samples = find_samples(arguments.sdk / "samples", set(arguments.samples))
    if not samples:
        sys.exit(f"sample_screenshots: no samples found in {arguments.sdk / 'samples'}")
    out = arguments.out.resolve()
    out.mkdir(parents=True, exist_ok=True)

    results = []
    for section, name, folder in samples:
        picture = out / f"{section}_{name}.png"
        picture.unlink(missing_ok=True)
        iso = build_iso(folder)
        if iso is None:
            verdict, note = "FAIL", "the build failed"
        elif not take_screenshot(arguments.bios.resolve(), iso, arguments.wait, picture):
            verdict, note = "FAIL", "no screenshot (xemu did not start or timed out)"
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
        results.append((section, name, verdict, note))
        print(f"sample_screenshots: {verdict} {section}/{name}: {note}", flush=True)

    write_contact_sheet(out, results)
    failed = sum(1 for result in results if result[2] != "PASS")
    print(f"sample_screenshots: done, {failed} failed of {len(results)}; contact sheet {out / 'index.html'}")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
