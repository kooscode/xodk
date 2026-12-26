#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The xodk tool's pieces that need no console (tools/xodk/xodk.py): settings from local.mk and XODK_TARGET=xemu, the INI
edits `console setup` makes, the log's --grep filter and late answers, and the status line's parsing."""
import argparse
import hashlib
import importlib.util
import io
import json
import os
import pathlib
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import urllib.request
import zipfile

TOOL = pathlib.Path(__file__).resolve().parents[2] / "tools" / "xodk" / "xodk.py"
specification = importlib.util.spec_from_file_location("xodk_tool", TOOL)
xodk = importlib.util.module_from_spec(specification)
specification.loader.exec_module(xodk)
failures = 0
# The checks' lines hold characters (±, Δ) that a Windows code page lacks.
sys.stdout.reconfigure(encoding="utf-8", errors="replace")


def check(condition, what):
    global failures
    print(f"xodk_tool_host: {'PASS' if condition else 'FAIL'} {what}", flush=True)
    failures += 0 if condition else 1


def stand_in_program(folder, name, source):
    """A Python script that stands in for a program the tool starts (xemu): on POSIX the script itself, run through
    its first line; on Windows, which starts no script that way, a .cmd beside it that runs it. There the tool holds
    cmd.exe's PID, and ends it together with the Python it started."""
    if sys.platform == "win32":
        (folder / f"{name}.py").write_text(source)
        launcher = folder / f"{name}.cmd"
        launcher.write_text(f'@"{sys.executable}" -I "%~dp0{name}.py" %*\n')
        return launcher
    program = folder / name
    program.write_text(f"#!{sys.executable}\n" + source)
    program.chmod(0o755)
    return program


folder = pathlib.Path(tempfile.mkdtemp(prefix="xodk_tool_host_"))
os.chdir(folder)
for name in ("XODK_CONSOLE", "XODK_FTP", "XODK_TARGET", "XODK_XEMU_FOLDER"):
    os.environ.pop(name, None)
(folder / "local.mk").write_text("XODK_CONSOLE := 10.1.2.3:2159  # the console\nXODK_FTP ?= 10.1.2.4\n")
check(xodk.console_setting("XODK_CONSOLE") == "10.1.2.3:2159" and xodk.console_setting("XODK_FTP") == "10.1.2.4", "local.mk's settings")
os.environ["XODK_CONSOLE"] = "10.9.9.9"
check(xodk.console_setting("XODK_CONSOLE") == "10.9.9.9", "the environment over local.mk")
del os.environ["XODK_CONSOLE"]

# XODK_TARGET=xemu: the running xemu's addresses (this process stands in for xemu's pid), whatever local.mk names.
xemu = folder / "xemu"
(xemu / "run").mkdir(parents=True)
(xemu / "run" / "status.json").write_text(json.dumps({"pid": os.getpid(), "xodk.consoleAddress": "localhost:12159",
                                                     "xodk.ftpAddress": "localhost:12121"}))
os.environ.update({"XODK_TARGET": "xemu", "XODK_XEMU_FOLDER": str(xemu)})
check(xodk.console_setting("XODK_CONSOLE") == "localhost:12159" and xodk.console_setting("XODK_FTP") == "localhost:12121",
      "XODK_TARGET=xemu takes the running xemu's addresses over local.mk")
(xemu / "run" / "status.json").write_text(json.dumps({"pid": 2 ** 22 + 12345, "xodk.consoleAddress": "localhost:12159"}))
check(xodk.console_setting("XODK_CONSOLE") is None, "XODK_TARGET=xemu with no xemu running names nothing")
del os.environ["XODK_TARGET"]

# The INI edits of `console setup`.
settings = "[dashboard]\r\ndashboard_1 = C:\\OXOS\\apps\\other.xbe\r\n\r\n[boot_video]\r\nboot_video_enabled = yes\r\n"
edited = xodk.ini_with_section_values(settings, "dashboard", {"dashboard_1": xodk.DASH_PATH, "dashboard_2": "C:\\OXOS\\apps\\other.xbe"})
values = xodk.ini_section_values(edited, "dashboard")
check(values == {"dashboard_1": xodk.DASH_PATH, "dashboard_2": "C:\\OXOS\\apps\\other.xbe"}, "the dashboard list with XODK Dash first")
check(xodk.ini_section_values(edited, "boot_video") == {"boot_video_enabled": "yes"}, "other sections kept")
added = xodk.ini_with_section_values("", "boot_video", {"boot_video_enabled": "no"})
check(xodk.ini_section_values(added, "boot_video") == {"boot_video_enabled": "no"}, "a missing section added")
check(xodk.ini_section_values(xodk.with_debugger_section("[other]\r\nx = 1\r\n"), "oxos_gdb").get("enabled") == "yes",
      "oxos_gdb turned on in oxos_extensions.ini")

# The log's --grep: whole lines only, across answers that cut lines.
out = io.BytesIO()
wrapper = io.TextIOWrapper(out, write_through=True)
sys.stdout = wrapper
output = xodk.LogOutput("title:")
for piece in (b"kernel: x\ntitle: fr", b"ame 1\nkernel: y\nti", b"tle: frame 2\n"):
    output.write(piece)
sys.stdout = sys.__stdout__
printed = out.getvalue()
check(printed == b"title: frame 1\ntitle: frame 2\n", f"--grep prints whole matching lines ({printed!r})")

# --timestamps puts the PC's time before each whole line; --file gets the same text appended.
out = io.BytesIO()
wrapper = io.TextIOWrapper(out, write_through=True)
sys.stdout = wrapper
with tempfile.TemporaryDirectory() as folder:
    path = pathlib.Path(folder) / "log.txt"
    path.write_bytes(b"earlier\n")
    with open(path, "ab") as file:
        output = xodk.LogOutput(None, True, file)
        for piece in (b"one\ntw", b"o\n"):
            output.write(piece)
    kept = path.read_bytes()
sys.stdout = sys.__stdout__
printed = out.getvalue()
stamped = re.fullmatch(rb"(\d\d:\d\d:\d\d\.\d\d\d one\n)(\d\d:\d\d:\d\d\.\d\d\d two\n)", printed)
check(stamped is not None and kept == b"earlier\n" + printed, f"--timestamps stamps whole lines, --file appends them ({printed!r}, {kept!r})")

# A late answer to an earlier log question, waiting in the socket, is dropped: the answer read is the one to this question.
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as console, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
    console.bind(("127.0.0.1", 0))
    console.settimeout(2)
    probe.bind(("127.0.0.1", 0))
    console.sendto(b"OXOS-LOG from=100 next=110 dropped=0\nold text\n", probe.getsockname())
    time.sleep(0.1)


    def answer_question():
        question, sender = console.recvfrom(64)
        position = question.split()[-1].decode()
        console.sendto(f"OXOS-LOG from={position} next={int(position) + 4} dropped=0\nnew\n".encode(), sender)


    thread = threading.Thread(target=answer_question)
    thread.start()
    answer = xodk.ask_log(probe, "127.0.0.1", 110, console.getsockname()[1])
    thread.join(5)
    check(answer is not None and answer[0] == 110 and answer[3] == b"new\n", f"a late log answer is dropped ({answer!r})")

# The profiler's report from a capture: frames, nested spans (self time without the child's) on two threads, a wait, the
# GPU's passes, counters and marks (the same capture as tools/vscode_extension/test/profile_model.test.js, which checks
# the view's numbers against these); and the ring read in written order, a slot being written (wrong sequence) dropped.
million = 1000000  # cycles a millisecond in the capture below (1e9 a second)
capture = {"format": "xodk-profile", "version": 1, "cyclesPerSecond": 1000 * million, "names": ["", "outer", "inner", "swap", "pass", "n", "m",
                                                                                    "OpenGL", "texture", "D:\\data.bin", "Work", "main"],
           "events": [[1, 0, 7, 1, 0, 1000 * million, 0], [2, 0, 7, 6, 0, 1, 0],
                      [3, 1 * million, 7, 2, 1, 0, 0], [4, 2 * million, 7, 2, 2, 0, 0],
                      [31, 3 * million, 7, 11, 0, 25771803776, 0], [32, 3 * million, 7, 12, 0, [1000, 200, 300, 400], 10],
                      [33, 3 * million, 7, 13, 0, 257, 2], [34, 4 * million, 7, 14, 0, [31, 250000, 1234], 0],
                      [35, 4 * million, 7, 15, 7, 1, 0], [36, 4 * million, 7, 16, 8, 21845 + 3 * 2 ** 32, 7],
                      [37, 4 * million, 7, 17, 0, [64, 32, 1, 0x83F3], 1],
                      [38, 4 * million, 7, 18, 9, 0, 1], [39, 4.5 * million, 7, 19, 9, 4096, 1],
                      [40, 4.6 * million, 7, 20, 0, [31, 0, 1], 0], [5, 5 * million, 7, 3, 2, 0, 0],
                      [6, 6 * million, 7, 3, 1, 0, 0], [7, 7 * million, 7, 7, 3, 0, 0], [8, 9 * million, 7, 8, 3, 0, 0],
                      [9, 10 * million, 7, 5, 5, 4, 0], [10, 10 * million, 7, 4, 6, 0, 0], [11, 10 * million, 7, 6, 0, 2, 0],
                      [12, 11 * million, 7, 9, 0, 4 * million, 2], [13, 11 * million, 7, 10, 4, 3 * million, 2],
                      [14, 12 * million, 9, 2, 1, 0, 0], [15, 13 * million, 9, 3, 1, 0, 0]],
           # Two samples of Work called from main: one inside inner (2 to 5 ms), one in the swap's wait (in no span).
           "pictures": {"format": "RGB565", "items": [[0, 2, 1, "APgfAA=="]]},
           "cpuSamples": {"hz": 1000, "words": 64, "dropped": 0, "stacks": [[10, 11]], "samples": [[2.5 * million, 7, 0], [7.5 * million, 7, 0]]}}
report = xodk.profile_report_data(capture)
outer, inner = report["spans"]["outer"], report["spans"]["inner"]
check(report["frames"]["count"] == 1 and abs(report["frames"]["averageMilliseconds"] - 10.0) < 1e-6, f"profile report: one frame of 10 ms ({report['frames']})")
check(outer["calls"] == 2 and abs(outer["milliseconds"] - 6.0) < 1e-6 and abs(outer["selfMilliseconds"] - 3.0) < 1e-6
      and abs(inner["milliseconds"] - 3.0) < 1e-6,
      f"profile report: a span's self time leaves its child's out ({outer}, {inner})")
check(abs(report["waits"]["swap"]["milliseconds"] - 2.0) < 1e-6 and report["gpu"]["frames"] == 1
      and abs(report["gpu"]["passes"]["pass"]["averageMilliseconds"] - 3.0) < 1e-6, f"profile report: waits and the GPU ({report['waits']}, {report['gpu']})")
check(report["counters"]["n"]["last"] == 4 and report["marks"]["m"] == 1, "profile report: counters and marks")
draws = report["draws"]
check(draws["count"] == 1 and abs(draws["averageMicroseconds"] - 2000.0) < 1e-6 and draws["elementsPerDraw"] == 6
      and [round(value, 2) for value in draws["parts"].values()] == [0.1, 0.2, 0.3, 0.4, 0.16, 0, 0, 0, 0, 1998.84]
      and draws["groupsSent"] == {"transform": 1.0, "blend": 1.0} and list(draws["bySpan"]) == ["inner"]
      and abs(draws["stagedKilobytesPerFrame"] - 128 / 1024) < 1e-9, f"profile report: a draw's parts, state and span ({draws})")
# The stack walker on a made-up title: outer (0x1000) calls inner (0x1100) with E8 at 0x1010 (returning to 0x1015);
# inner keeps 8 bytes on the stack (CFA=ESP+12), outer 0 (CFA=ESP+4) and returns to 0x9999 (outside the code: the end).
code = xodk.TitleCode.__new__(xodk.TitleCode)
code.rows = [(0x1000, 0x1100, "ESP", 4, {}), (0x1100, 0x1200, "ESP", 12, {})]
code.row_starts = [row[0] for row in code.rows]
code.function_starts, code.function_names = [0x1000, 0x1100], ["outer", "inner"]
code.text_start = 0x1000
code.text = bytearray(0x200)
code.text[0x10] = 0xE8
code.text = bytes(code.text)
# Its line tables, as llvm-symbolizer would give them: the sample's address in inner, the call's in outer.
code.located = {0x1150: [("inner", "", xodk.TitleCode.OTHER)], 0x1014: [("outer", "", xodk.TitleCode.OTHER)]}
esp = 0x5000
words = [0, 0, 0x1015, 0x9999]  # inner's 8 bytes, the return into outer, outer's return out of the code
walked = code.walk(0x1150, esp, 0, words, True)
check(walked == [0x1150, 0x1015], f"profile samples: a stack walked with the unwind rows ({[hex(frame) for frame in walked]})")
# A sample whose words end before inner's return address: the walk says the stack goes deeper.
walked = code.walk(0x1150, esp, 0, [0, 0], True)
check(walked == [0x1150, xodk.TitleCode.DEEPER], f"profile samples: a stack deeper than the sample's words ({walked})")
# A sample of the sparse kind: only the words that matter, by index from esp. inner with a 400-byte frame (CFA=ESP+400)
# finds its return address at index 99.
code.rows = [(0x1000, 0x1100, "ESP", 4, {}), (0x1100, 0x1200, "ESP", 400, {})]
walked = code.walk(0x1150, esp, 0, {0: 0, 99: 0x1015, 100: 0x9999}, True)
code.rows = [(0x1000, 0x1100, "ESP", 4, {}), (0x1100, 0x1200, "ESP", 12, {})]
check(walked == [0x1150, 0x1015], f"profile samples: a deep frame's return address from the sparse words ({walked})")
# A sample of OXOS's scanned kind as the console sends it: the head, 2 stack words, the scan's counts, then entries by
# offset (inner's return address at word 99): walked and named like any other.
code.rows = [(0x1000, 0x1100, "ESP", 4, {}), (0x1100, 0x1200, "ESP", 400, {})]
record = (xodk.SAMPLE.pack(1234, 0x1150, esp, 0, 7, 0, 0, 2, 0) + struct.pack("<2I", 0, 0) + xodk.SAMPLE_SCAN_COUNTS.pack(2, 0)
          + xodk.SAMPLE_SCAN_ENTRY.pack(99, 0x1015) + xodk.SAMPLE_SCAN_ENTRY.pack(100, 0x9999))
frame_table = xodk.CodeFrames()
scanned_stacks, scanned_samples, scanned_levels, scanned_deltas = xodk.profile_cpu_stacks([record], code, 2, frame_table, True)
scanned_stacks = [[frame_table.frames[index][0] for index in stack] for stack in scanned_stacks]
code.rows = [(0x1000, 0x1100, "ESP", 4, {}), (0x1100, 0x1200, "ESP", 12, {})]
check(scanned_stacks == [["inner", "outer"]] and scanned_samples == [[1234, 7, 0]] and scanned_levels == [0] and scanned_deltas == [],
      f"profile samples: a scanned sample walked to its outermost function ({scanned_stacks}, {scanned_samples}, {scanned_levels})")
# A sample record with hardware counter deltas (contract C3, sampler revision 2): the two 32-bit deltas follow the
# 28-byte header and the stack words follow them.
pmc_record = (xodk.SAMPLE.pack(1234, 0x1150, esp, 0, 7, 0, 0, 2, 0) + struct.pack("<2I", 100, 200) + struct.pack("<2I", 0, 0))
pmc_table = xodk.CodeFrames()
code.rows = [(0x1000, 0x1100, "ESP", 4, {}), (0x1100, 0x1200, "ESP", 12, {})]
_, pmc_samples, _, pmc_deltas = xodk.profile_cpu_stacks([pmc_record], code, 2, pmc_table, pmc=True)
check(pmc_samples == [[1234, 7, 0]] and pmc_deltas == [[100, 200]] and scanned_levels == [0],
      f"profile samples: counter deltas after the sample header ({pmc_deltas}, {pmc_samples})")
header_pmc = xodk.SAMPLE_HEADER.match(b"OXOS-SAMPLES from=5155 next=5160 dropped=0 size=36 pmc=1\n")
header_both = xodk.SAMPLE_HEADER.match(b"OXOS-SAMPLES from=5160 next=5177 dropped=5160 size=40 scan=8 pmc=1\n")
check(header_pmc and header_pmc.group(4) == b"36" and header_pmc.group(6) == b"1" and header_both and header_both.group(5) == b"8"
      and header_both.group(6) == b"1", "profile samples: the sampler's pmc headers parse")
names_ipc, selects_ipc = xodk.profile_counter_setup("ipc")
names_float, selects_float = xodk.profile_counter_setup("float")
names_custom, selects_custom = xodk.profile_counter_setup("dcu_lines_in,FP_ASSIST")
check(names_ipc == ("INST_RETIRED", "CPU_CLK_UNHALTED") and selects_ipc == [0x000300C0, 0x00030079]
      and names_float == ("FP_MMX_TRANS", "FP_ASSIST") and selects_float == [0x000300CC, 0x00030011]
      and names_custom == ("DCU_LINES_IN", "FP_ASSIST") and selects_custom == [0x00030045, 0x00030011],
      f"profile counters: presets and selects ({selects_ipc}, {selects_float}, {selects_custom})")
# The sampler's Where and IRQL classify each sample, and kernel stretches are named by their level.
classification = [xodk.SAMPLE.pack(1, 0x1150, esp, 0, 7, 0, 0, 0, 0), xodk.SAMPLE.pack(2, 0x1150, esp, 0, 7, 0, 26, 0, 0),
                  xodk.SAMPLE.pack(3, 0x80012345, esp, 0, 7, 1, 0, 0, 0), xodk.SAMPLE.pack(4, 0x80012345, esp, 0, 7, 1, 2, 0, 0),
                  xodk.SAMPLE.pack(5, 0x80012345, esp, 0, 7, 1, 28, 0, 0), xodk.SAMPLE.pack(6, 0x80012345, esp, 0, 7, 3, 2, 0, 0)]
level_table = xodk.CodeFrames()
level_stacks, level_samples, sample_levels, _ = xodk.profile_cpu_stacks(classification, code, 0, level_table)
level_labels = [[level_table.frames[index][0] for index in stack] for stack in level_stacks]
check(sample_levels == [0, 1, 2, 3, 4, 5] and level_labels[1][0] == "(kernel, passive or APC)"
      and level_labels[2][0] == "(kernel, dispatch)" and level_labels[3][0] == "(kernel, above dispatch)"
      and level_labels[4][0] == "(OXOS extension)",
      f"profile samples: Where and IRQL split kernel and interrupt contexts ({sample_levels}, {level_labels})")
# Kernel function names from oxoskrnl.elf: a kernel sample's instruction pointer becomes a child of its level frame.
class StubKernelSymbols:
    def lookup(self, address):
        return "KeWaitForSingleObject" if address == 0x80012345 else None


stub_table = xodk.CodeFrames()
stub_stacks, _, _, _ = xodk.profile_cpu_stacks([xodk.SAMPLE.pack(9, 0x80012345, esp, 0, 7, 1, 2, 0, 0)], code, 0, stub_table,
                                               kernel_symbols=StubKernelSymbols())
stub_labels = [[stub_table.frames[index][0] for index in stack] for stack in stub_stacks]
check(stub_labels == [["KeWaitForSingleObject", "(kernel, dispatch)"]]
      and xodk.KernelSymbols.short_name("long __cdecl xk::filesystems::MountDiskVolume(struct _DEVICE_OBJECT *)") == "xk::filesystems::MountDiskVolume"
      and xodk.KernelSymbols.short_name("unsigned char __cdecl CallTitleRoutine<unsigned char, void *>(void *, void *)") == "CallTitleRoutine<unsigned char, void *>",
      f"profile samples: kernel functions from symbols under their level frame ({stub_labels})")
# Interrupted in the kernel: its words are skipped up to the first one that returns into the title after a call.
walked = code.walk(0x80012345, esp, 0, [0x80001111, 0x1016, 0x1015, 0x9999], False)
check(walked == [None, 0x1015], f"profile samples: a kernel stretch skipped to the title's return address ({walked})")
# Two captures side by side (the same one twice): the rows VS Code's comparison gives too (profile_model.test.js).
compared = [[row["section"], row["name"], round(row["a"], 6)] for row in xodk.profile_compare_rows(report, report)]
check(compared == [["frames", "average", 10], ["frames", "longest", 10], ["frames", "GPU average", 4], ["GPU passes", "pass", 3],
                   ["spans (self, ms/frame)", "inner", 3], ["spans (self, ms/frame)", "outer", 3], ["GPU waits (ms/frame)", "swap", 2],
                   ["draws", "per frame", 1], ["draws", "CPU per draw", 2000], ["CPU self time", "Work", 100],
                   ["CPU self samples (per frame)", "Work", 2], ["files", "calls", 1], ["files", "total time", 0.5],
                   ["files", "bytes read", 4], ["resources", "texture", 21.333008]]
      and all(row["a"] == row["b"] for row in xodk.profile_compare_rows(report, report)), f"profile compare: the rows of two captures ({compared})")
pictures = report["pictures"]
check(pictures["count"] == 1 and pictures["draws"][0]["picture"] == 0 and pictures["draws"][0]["width"] == 2 and pictures["draws"][0]["upsideDown"]
      and pictures["draws"][0]["span"] == "inner",
      f"profile report: a frame's pictures linked to their draws ({pictures})")
with tempfile.TemporaryDirectory() as folder:
    capture_file = pathlib.Path(folder) / "capture.xprof"
    capture_file.write_text(json.dumps(capture))
    written = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "pictures", str(capture_file), str(pathlib.Path(folder) / "out")],
                             capture_output=True, text=True, timeout=60)
    png = pathlib.Path(folder) / "out" / "draw_0000.png"
    check(written.returncode == 0 and png.is_file() and png.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n"
          and "inner" in (pathlib.Path(folder) / "out" / "index.txt").read_text(), f"profile pictures: PNG files and an index ({written.stdout.strip()})")
cpu = report["cpu"]
leveled = json.loads(json.dumps(capture))
leveled["cpuSamples"]["levels"] = [0, 3]
leveled_cpu = xodk.profile_report_data(leveled)["cpu"]
check(leveled_cpu["levels"] == {"title passive": {"samples": 1, "share": 0.5}, "kernel dispatch": {"samples": 1, "share": 0.5}},
      f"profile report: samples by level ({leveled_cpu['levels']})")
# Hardware counters: totals and per-function self and total from sample deltas, rates per 1,000 instructions or per ms;
# per-frame and per-span totals from the recorder's counter events.
counted = json.loads(json.dumps(capture))
counted["cpuSamples"]["counters"] = {"events": ["INST_RETIRED", "CPU_CLK_UNHALTED"], "deltas": [[0, 0], [100, 200]]}
counted["events"].append([99, 8 * million, 7, 25, 1, [30, 40], 0])
counted["events"].append([100, 6 * million, 7, 24, 0, [5, 6], 2])
counted_cpu = xodk.profile_report_data(counted)["cpu"]
counter_report = counted_cpu.get("counters", {})
work = next((entry for entry in counter_report.get("functions", []) if entry["function"] == "Work"), {})
main_entry = next((entry for entry in counter_report.get("functions", []) if entry["function"] == "main"), {})
check(counter_report.get("totals") == [100, 200] and counter_report.get("rates", {}).get("unit") == "per 1000 instructions"
      and abs(counter_report["rates"]["value"] - 2000.0) < 1e-9 and work.get("self") == [100, 200] and work.get("total") == [100, 200]
      and main_entry.get("self") == [0, 0] and main_entry.get("total") == [100, 200]
      and counter_report.get("spans", {}).get("outer", {}).get("total") == [30, 40]
      and counter_report.get("frames", {}).get("count") == 1 and counter_report["frames"]["highest"] == [5, 6],
      f"profile report: hardware counters per function, span and frame ({counter_report})")
totals_only = json.loads(json.dumps(capture))
totals_only.pop("cpuSamples")
totals_only["pmc"] = {"events": ["DCU_LINES_IN", "L2_LINES_IN"], "totals": [400, 100], "seconds": 2.0}
totals_counters = xodk.profile_report_data(totals_only)["cpu"].get("counters", {})
check(totals_counters.get("totals") == [400, 100] and abs(totals_counters["rates"]["values"]["DCU_LINES_IN"] - 0.2) < 1e-9
      and totals_counters.get("functions") == [], f"profile report: counter totals without samples ({totals_counters})")
calls = cpu["callTree"]["children"]
check(len(calls) == 1 and calls[0]["function"] == "main" and calls[0]["totalMilliseconds"] == 2.0 and calls[0]["selfMilliseconds"] == 0.0
      and calls[0]["children"][0]["function"] == "Work" and calls[0]["children"][0]["selfMilliseconds"] == 2.0,
      f"profile report: the main thread's call tree in ms a frame ({cpu['callTree']})")
check(cpu["samples"] == 2 and cpu["self"][0] == {"function": "Work", "samples": 2, "share": 1.0} and cpu["threads"] == {"main thread": 2}
      and {entry["function"] for entry in cpu["total"]} == {"Work", "main"} and set(cpu["bySpan"]) == {"inner", "(no span)"},
      f"profile report: CPU samples by function and span ({cpu})")
files = report["files"]
check(files["calls"] == 1 and files["readBytes"] == 4096 and files["byPath"]["D:\\data.bin"]["reads"] == 1
      and abs(files["slowest"][0]["milliseconds"] - 0.5) < 1e-9, f"profile report: file calls by path ({files})")
resources = report["resources"]
check(resources["count"] == 1 and resources["byKind"] == {"texture": {"count": 1, "bytes": 21845}}
      and resources["largest"][0] == {"kind": "texture", "name": 3, "bytes": 21845, "levels": 7, "width": 64, "height": 32, "depth": 1,
                                      "format": "DXT5", "faces": 1}, f"profile report: a resource inventory ({resources})")
frame = report["capturedFrame"]
check(frame["draws"] == 1 and abs(frame["gpuMilliseconds"] - 0.25) < 1e-9 and frame["pixels"] == 1234 and list(frame["bySpan"]) == ["inner"],
      f"profile report: a captured frame's GPU time and pixels by draw ({frame})")
# Unmeasured draws in a captured frame: a draw in the title's pixel query between two measured draws is counted
# and the second measured draw's GPU time (since the report before) includes it.
unmeasured = json.loads(json.dumps(capture))
un_names = unmeasured["names"]
for text in ("captured frame unmeasured: query", "captured frame unmeasured: slots", "captured frame unmeasured: collecting"):
    un_names.append(text)
un_events = unmeasured["events"]
picture_at = next(index for index, event in enumerate(un_events) if event[0] == 40)
un_events[picture_at + 1:picture_at + 1] = [
    [50, 4.7 * million, 7, 11, 0, 1_000_000 | (6 << 32), 0],
    [51, 4.8 * million, 7, 11, 0, 2_000_000 | (6 << 32), 0],
    [52, 4.9 * million, 7, 14, 0, [51, 500000, 10], 0],
]
frame_at = next(index for index, event in enumerate(un_events) if event[3] == 6 and event[5] == 2)
un_events[frame_at + 1:frame_at + 1] = [
    [60, 10.1 * million, 7, 5, len(un_names) - 3, 1, 0],
    [61, 10.2 * million, 7, 5, len(un_names) - 2, 0, 0],
    [62, 10.3 * million, 7, 5, len(un_names) - 1, 0, 0],
]
un_report = xodk.profile_report_data(unmeasured)
un_frame = un_report["capturedFrame"]
un_order = un_frame["inOrder"]
check(un_frame["draws"] == 2 and un_frame["totalDraws"] == 3 and un_frame["unmeasured"] == {"query": 1, "slots": 0, "collecting": 0}
      and len(un_order) == 2 and not un_order[0].get("includesUnmeasured") and un_order[1].get("includesUnmeasured") is True
      and un_frame["costliest"][0].get("includesUnmeasured") is True
      and not any(name.startswith("captured frame unmeasured") for name in un_report["counters"]),
      f"profile report: unmeasured draws by cause and the warning on a draw whose GPU time includes them ({un_frame})")
# The NV2A pipeline records (XN1/XN2): a combiner set-up with a dead stage and a bound-but-unread unit, a vertex
# program, a draw pipeline with depth culling off, and texture sampling with anisotropy on a large linear texture
# without mipmaps and a texture shader stage read by nothing.
nv2a_capture = json.loads(json.dumps(capture))
nv_events = nv2a_capture["events"]
setup_value = (2 | (0 << 8) | (1 << 16) | (3 << 20) | (1 << 24) | (0xA << 40) | (4 << 48) | (0 << 51))
program_value = (0 | (0x9 << 2) | (0x9 << 18) | (10 << 34))
depth_facts = 12  # 16-bit depth and the title turned it off
frame_flags = 1 | 4 | 8 | (0xF << 4)  # blend, depth write, stencil, all colour channels
pipeline_value = 23 | (16 << 16) | (depth_facts << 24) | (frame_flags << 32)
pipeline_extra = 4 | (1 << 4) | (1 << 5) | (1 << 7) | (1 << 8) | (1 << 12)
unit0 = 1 | (1 << 2) | (1 << 4) | (2 << 5) | (1 << 9) | (3 << 13)
unit1 = 1 | 2 | (1 << 4) | (1 << 7) | (1 << 9) | (1 << 13)
sampling_packed = unit0 | (unit1 << 16)
after_draw = next(index for index, event in enumerate(nv_events) if event[0] == 34) + 1
nv_events[after_draw:after_draw] = [
    [70, 4.1 * million, 7, 64, 7, [setup_value & 0xFFFFFFFF, setup_value >> 32], 2],
    [71, 4.1 * million, 7, 65, 23, program_value, 16],
    [72, 4.1 * million, 7, 66, 7, pipeline_value, pipeline_extra],
    [73, 4.2 * million, 7, 67, 0, [sampling_packed & 0xFFFFFFFF, sampling_packed >> 32], 0],
]
nv2a = xodk.profile_report_data(nv2a_capture).get("nv2a")
setup_row = nv2a["combinerSetups"][0] if nv2a and nv2a["combinerSetups"] else {}
program_row = nv2a["programs"][0] if nv2a and nv2a["programs"] else {}
finding_ids = [finding["id"] for finding in nv2a["findings"]] if nv2a else []
check(nv2a is not None and setup_row.get("setup") == 7 and setup_row.get("stages") == 2 and setup_row.get("deadStages") == [1]
      and setup_row.get("readsTextureUnits") == [0] and setup_row.get("enabledTextureUnits") == [0, 1]
      and setup_row.get("constantsRead") == [[0, 0]] and setup_row.get("finalInputs") == ["B", "D"]
      and setup_row.get("perStageConstants") is True and setup_row.get("draws") == 1,
      f"profile NV2A: a combiner set-up record ({setup_row})")
check(program_row.get("serial") == 23 and program_row.get("slots") == 16 and program_row.get("kind") == "ARB"
      and program_row.get("attributesRead") == [0, 3] and program_row.get("outputsWritten") == ["position", "diffuse"]
      and program_row.get("constantsRead") == 10 and program_row.get("vertexLoad") == 96 and program_row.get("draws") == 1,
      f"profile NV2A: a vertex program record ({program_row})")
pipeline = nv2a["drawPipeline"]
check(pipeline["draws"] == 1 and pipeline["byPrimitive"] == {"triangles": 1} and pipeline["indexed"] == 1
      and pipeline["byVertexSource"] == {"client arrays": 1} and pipeline["byShader"] == {"fixedFunction": 0, "program": 1}
      and pipeline["depthCulling"] == {"on": 0, "off": 1, "stencilFail": 0, "depth16": 1, "titleOff": 1}
      and pipeline["blendOn"] == 1 and pipeline["depthWriteOn"] == 1 and pipeline["stencilOn"] == 1,
      f"profile NV2A: the draw pipeline summary ({pipeline})")
sampling_row = nv2a["sampling"]
check(sampling_row["draws"] == 1 and sorted((row["minify"], row["anisotropy"], row["draws"], row["pixels"])
                                                 for row in sampling_row["byFilter"]) == [("linear", 4, 1, 1234), ("nearest", 1, 1, 1234)]
      and sampling_row["units"]["anisotropic"] == 1 and sampling_row["units"]["noMipmaps"] == 1
      and sampling_row["units"]["linear"] == 1 and sampling_row["units"]["textureShader"] == 2,
      f"profile NV2A: texture sampling by filter and anisotropy ({sampling_row})")
check(finding_ids == ["F1", "F2", "F4", "F5", "F6", "F7", "F10"]
      and next(finding for finding in nv2a["findings"] if finding["id"] == "F10")["details"] == {"16-bit depth, title turned it off": 1},
      f"profile NV2A: the findings from the pipeline records ({finding_ids})")
# XN4: render targets, geometry findings (F13-F17), compression hazards (F12) and the hardware tile check.
def pack_target(width=640, height=480, samples=0, color=3, depth=2, has_color=True, has_depth=True, has_stencil=True,
                swizzled=False, color_stand_in=False, tiled=True, compressed=True, source=1, tile=1, first_tag=0, nicest=False):
    value = (width & 0xFFF) | ((height & 0xFFF) << 12) | ((samples & 3) << 24) | ((color & 0xF) << 26) | ((depth & 3) << 30)
    flags = ((1 if has_color else 0) | (2 if has_depth else 0) | (4 if has_stencil else 0) | (8 if swizzled else 0)
             | (0x10 if color_stand_in else 0) | (0x20 if tiled else 0) | (0x40 if compressed else 0))
    value |= flags << 33
    value |= (source & 7) << 40
    value |= (tile if tiled else 0) << 43
    value |= (first_tag if tiled and compressed else 0) << 46
    value |= (1 << 63) if nicest else 0
    return [value & 0xFFFFFFFF, value >> 32]


target_normal = xodk.profile_decode_target(1, pack_target())
target_swizzled = xodk.profile_decode_target(2, pack_target(width=256, height=256, swizzled=True, color=3,
                                                         tiled=False, compressed=False, source=4, has_stencil=False))
check(target_normal["width"] == 640 and target_normal["height"] == 480 and target_normal["samples"] == 1
      and target_normal["colorFormat"] == "RGBA8888" and target_normal["depthFormat"] == "Z24S8"
      and target_normal["hasColor"] and target_normal["hasDepth"] and target_normal["hasStencil"]
      and not target_normal["swizzled"] and target_normal["depthTiled"] and target_normal["depthCompressed"]
      and target_normal["depthSource"] == "window" and target_normal["depthTile"] == 1 and target_normal["depthFirstTag"] == 0
      and target_normal["multisampleFilter"] == "tent" and xodk.profile_target_culling_reasons(target_normal) == []
      and xodk.profile_target_culling_reasons(target_swizzled) == ["depth texture", "power-of-two (swizzled) depth target", "not tiled"]
      and xodk.profile_target_culling_reasons(xodk.profile_decode_target(3, pack_target(depth=1, has_stencil=False, source=1)))
      == ["16-bit depth"],
      f"profile NV2A: TARGET records decoded and the depth culling reasons ({target_normal['colorFormat']}, {target_swizzled['depthSource']})")
geometry_decoded = xodk.profile_decode_draw_geometry([9000, 3000], 16)
check(geometry_decoded["misses"] == 9000 and geometry_decoded["triangles"] == 3000
      and abs(geometry_decoded["missRatio"] - 3.0) < 1e-9 and geometry_decoded["cacheSize"] == 16,
      f"profile NV2A: DRAW_GEOMETRY's misses per triangle ({geometry_decoded})")
# A capture with targets, compression hazards, GL_ALWAYS with depth writes, fat unindexed and poorly ordered meshes.
nv4 = json.loads(json.dumps(nv2a_capture))
nv4_names = nv4["names"]
nv4_names += ["depth-only clears leaving stencil a frame", "DrawMesh (main.cpp:90)"]
clear_name, mesh_name = len(nv4_names) - 2, len(nv4_names) - 1
events4 = nv4["events"]
draw31 = next(index for index, event in enumerate(events4) if event[0] == 31)
events4.insert(draw31, [89, 2.4 * million, 7, 68, 1, pack_target(), 0])
fat_pipeline_value = (40 << 16) | (1 << 24) | ((1 | 4) << 32)
fat_pipeline_extra = 4 | (1 << 13)
indexed_value = (24 << 16) | (1 << 24) | ((4) << 32)
indexed_extra = 4 | (1 << 4)
events4 += [
    [90, 2.5 * million, 7, 68, 2, pack_target(width=256, height=256, swizzled=True, tiled=False, compressed=False,
                                                source=4, has_stencil=False), 0],
    [91, 3.5 * million, 7, 11, mesh_name, (7200 << 32) | 1000, 0],
    [92, 3.5 * million, 7, 66, 1, fat_pipeline_value, fat_pipeline_extra],
    [93, 3.5 * million, 7, 14, 0, [91, 2000000, 12000], 0],
    [94, 3.6 * million, 7, 11, mesh_name, (9000 << 32) | 1000, 0],
    [95, 3.6 * million, 7, 66, 1, indexed_value, indexed_extra],
    [96, 3.6 * million, 7, 69, 0, [9000, 3000], 16],
    [97, 3.6 * million, 7, 14, 0, [94, 1000000, 30000], 0],
    [98, 3.7 * million, 7, 5, clear_name, 2, 0],
]
nv4_report = xodk.profile_report_data(nv4, finding_settings={"alwaysDepthMinPixels": 10000})
nv4_summary = nv4_report.get("nv2a") or {}
nv4_ids = [finding["id"] for finding in nv4_summary.get("findings", [])]
target_rows = {row["target"]: row for row in nv4_summary.get("targets", [])}
check(sorted(target_rows) == [1, 2] and target_rows[1]["draws"] == 1 and target_rows[2]["draws"] == 2 and target_rows[1]["depthCulling"]
      and not target_rows[2]["depthCulling"] and target_rows[2]["depthCullingReasons"] == ["depth texture", "power-of-two (swizzled) depth target", "not tiled"]
      and "F12" in nv4_ids and "F13" in nv4_ids and "F14" in nv4_ids and "F15" in nv4_ids and "F16" in nv4_ids and "F17" in nv4_ids
      and nv4_summary["drawPipeline"]["depthAlwaysWriteOn"] == 1 and nv4_summary["drawPipeline"]["byVertexBytes"].get("40") == 1
      and next(f for f in nv4_summary["findings"] if f["id"] == "F12")["details"] == {"clears": 2, "frames with clears": 1},
      f"profile NV2A: targets, F12-F17 and geometry tables ({nv4_ids})")
# OXOS-NV2A? tiles: parsing, a matching target and a compression mismatch.
hardware_line = ("OXOS-NV2A tsc=0000012a05f20000 put=0002a4c0 get=0002a1f8 status=00000001 idle=1 "
                 "tile1=03c00003,03ffffff,00001400 zcomp1=80000040")
parsed_hardware = xodk.profile_parse_nv2a_answer(hardware_line)
hardware_target = {"target": 1, "depthTiled": True, "depthTile": 1, "depthCompressed": True, "depthFirstTag": 0x100}
hardware_match = xodk.profile_nv2a_hardware_check([hardware_target], parsed_hardware, only=1)
hardware_bad = xodk.profile_nv2a_hardware_check([{**hardware_target, "depthFirstTag": 0x200}], parsed_hardware, only=1)
check(parsed_hardware["tiles"][1]["start"] == 0x03c00003 and parsed_hardware["zcomp"][1] == 0x80000040
      and hardware_match["targetsChecked"] == 1 and hardware_match["mismatches"] == []
      and len(hardware_bad["mismatches"]) == 1 and hardware_bad["mismatches"][0]["what"] == "depth compression",
      f"profile NV2A: OXOS-NV2A? tiles parsed and compared with the TARGET records ({hardware_match}, {hardware_bad})")

# XN5: push buffer positions joined with the sampler's GPU get/put fields; GPU time by call site, set-up, program and pass.
base_push = 0x01000000
size_push = 0x1000
gpu_capture = {
    "format": "xodk-profile", "version": 1, "cyclesPerSecond": 1000 * million,
    "names": ["", "render"], "pushBuffer": {"base": base_push, "size": size_push},
    "events": [
        [1, 0, 7, 1, 0, 1000 * million, 0], [2, 0, 7, 6, 0, 1, 0],
        [3, 0.5 * million, 7, 2, 1, 0, 0],
        [4, 2 * million, 7, 11, 0, 1000 + (6 << 32), 0],
        [5, 2 * million, 7, 70, 0, 0x100, 0],
        [6, 2 * million, 7, 64, 7, [0, 0], 2],
        [7, 2 * million, 7, 65, 23, 0, 105],
        [8, 2 * million, 7, 66, 7, (23 | (16 << 16) | (1 << 24)) + 1 * 2 ** 32, 4 | (1 << 7)],
        [9, 4 * million, 7, 11, 0, 1000 + (900 << 32), 0],
        [10, 4 * million, 7, 70, 0, 0x800, 0],
        [11, 4 * million, 7, 66, 7, (23 | (16 << 16) | (1 << 24)) + 1 * 2 ** 32, 4 | (1 << 7)],
        [12, 5 * million, 7, 3, 1, 0, 0],
        [13, 10 * million, 7, 6, 0, 2, 0],
        [14, 10 * million, 7, 71, 0, 0xF00, 1],
    ],
    "cpuSamples": {"hz": 1000, "words": 16, "mode": "all", "dropped": 0, "stacks": [[]],
                   "samples": [[t * million, 7, 0] for t in range(1, 7)],
                   "gpu": [[base_push + off, base_push + put, busy] for off, put, busy in (
                       (0x100, 0x500, 1), (0x200, 0x500, 1), (0x400, 0x600, 1),
                       (0x800, 0xA00, 1), (0x900, 0xC00, 1), (0xF00, 0xF00, 0))]},
}
gpu_sampling = xodk.profile_report_data(gpu_capture).get("gpuSampling") or {}
check(gpu_sampling.get("gpuSamples") == 6 and gpu_sampling.get("busySamples") == 5 and gpu_sampling.get("drawSamples") == 5
      and gpu_sampling.get("idleSamples") == 1 and gpu_sampling.get("otherSamples") == 0
      and abs(gpu_sampling.get("estimatedDrawGpuMilliseconds", 0) - 5.0) < 1e-9
      and gpu_sampling["byCallSite"][0]["site"] == "(the SDK's own)" and gpu_sampling["byCallSite"][0]["draws"] == 2
      and gpu_sampling["byCallSite"][0]["samples"] == 5 and abs(gpu_sampling["byCallSite"][0]["gpuMilliseconds"] - 5.0) < 1e-9
      and gpu_sampling["byCombinerSetup"][0]["setup"] == 7 and gpu_sampling["byCombinerSetup"][0]["stages"] == 2
      and gpu_sampling["byProgram"][0]["serial"] == 23 and gpu_sampling["byProgram"][0]["slots"] == 105
      and gpu_sampling["byProgram"][0]["samples"] == 5 and gpu_sampling["byPass"][0]["span"] == "render"
      and gpu_sampling["byPass"][0]["samples"] == 5,
      f"profile GPU sampling: get/put joined to draw blocks by call site, set-up, program and pass ({gpu_sampling})")
gpu_record = xodk.SAMPLE.pack(1000, 0x1150, 0x5000, 0, 7, 0, 0, 2, 0x34) + struct.pack("<II", 1, 2) + struct.pack("<II", base_push + 0x200, base_push + 0x500) + struct.pack("<2I", 0, 0)
gpu_nopmc = xodk.SAMPLE.pack(1000, 0x1150, 0x5000, 0, 7, 0, 0, 2, 0x10) + struct.pack("<II", base_push + 0x300, base_push + 0x600) + struct.pack("<2I", 0, 0)
check(xodk.profile_sample_gpu_fields([gpu_record], pmc=True) == [[base_push + 0x200, base_push + 0x500, 1]]
      and xodk.profile_sample_gpu_fields([gpu_nopmc], pmc=False) == [[base_push + 0x300, base_push + 0x600, 0]]
      and xodk.profile_sample_gpu_fields([gpu_record], pmc=False) == [[base_push + 0x200, base_push + 0x500, 1]]
      and xodk.profile_sample_gpu_fields([gpu_nopmc], pmc=False) == [[base_push + 0x300, base_push + 0x600, 0]],
      "profile GPU sampling: the record's get, put and busy fields after the counters")

# The same capture with lines (code frames): the draws by the line that called the GL, a file call and the allocations
# outstanding by the title's line that made them (the allocator and the C library's frames passed over), and the title's
# lines in the CPU samples.
lined = json.loads(json.dumps(capture))
lined_names = lined["names"]


def lined_name(text):
    lined_names.append(text)
    return len(lined_names) - 1


lined["events"][4][4] = lined_name("DrawCrates (main.cpp:40)")
lined["events"][11][5] = 1
lined["codeFrames"] = [[lined_name("fread"), lined_name("stdio.c:10"), 0], [lined_name("LoadPart"), lined_name("main.cpp:80"), 2],
                       [11, lined_name("main.cpp:200"), 2], [lined_name("malloc"), lined_name("heap.cpp:50"), 0],
                       [lined_name("KeepBuffer"), lined_name("main.cpp:120"), 2], [10, lined_name("main.cpp:30"), 2]]
lined["callStacks"] = [[0, 1, 2], [3, 4, 2]]
lined["allocations"] = {"made": 10, "untracked": 0, "bytesMade": 5000, "records": 100, "outstanding": [[300, 0, 1], [200, 1, 1]]}
lined["cpuSamples"]["frameStacks"] = [[5, 2]]
lined_report = xodk.profile_report_data(lined)
check(lined_report["draws"]["bySite"][0]["site"] == "DrawCrates (main.cpp:40)" and lined_report["draws"]["bySite"][0]["draws"] == 1
      and lined_report["capturedFrame"]["costliest"][0]["site"] == "DrawCrates (main.cpp:40)",
      f"profile report: draws by the line that called the GL ({lined_report['draws']['bySite']})")
check(lined_report["files"]["bySite"][0]["site"] == "LoadPart (main.cpp:80)"
      and lined_report["files"]["bySite"][0]["stack"] == ["LoadPart (main.cpp:80)", "main (main.cpp:200)"],
      f"profile report: file calls by the title's line that made them ({lined_report['files'].get('bySite')})")
held = lined_report["allocations"]
check(held["outstanding"] == 2 and held["outstandingBytes"] == 500 and held["bySite"][0]["site"] == "KeepBuffer (main.cpp:120)" and held["bySite"][0]["count"] == 2
      and held["bySite"][0]["firstFrame"] == 0 and held["bySite"][0]["lastFrame"] == 1,
      f"profile report: outstanding allocations by the line that made them ({held})")
lined_calls = lined_report["cpu"]["callTree"]["children"][0]["children"][0]
check(lined_report["cpu"]["titleLines"][0]["line"] == "Work (main.cpp:30)" and lined_report["cpu"]["titleLines"][0]["samples"] == 2
      and lined_calls["lines"][0]["line"] == "main.cpp:30", f"profile report: the title's lines in the CPU samples ({lined_report['cpu']['titleLines']})")
# OXOS-MEM? / OXOS-MEMW (contract C2): the header line and bytes after the LF, a late answer to another address
# skipped, a short read at an unreadable page, and a word written back with its old value.
memory = bytearray(b"XBEH" + b"\0" * 12 + b"tail")
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server:
    server.bind(("127.0.0.1", 0))
    server.settimeout(0.2)
    serving = threading.Event()
    serving.set()


    def serve_memory():
        while serving.is_set():
            try:
                question, sender = server.recvfrom(256)
            except socket.timeout:
                continue
            tokens = question.split()
            if question.startswith(b"OXOS-MEM? ") and len(tokens) == 3:
                address, length = int(tokens[1], 16), int(tokens[2])
                if address == 0x10000:
                    server.sendto(b"OXOS-MEM at=00020000 len=0 tsc=0000000000000001\n", sender)  # a late answer
                data = bytes(memory[address - 0x10000:address - 0x10000 + length]) if 0x10000 <= address < 0x10000 + len(memory) else b""
                server.sendto(f"OXOS-MEM at={address:08x} len={len(data)} tsc=00000003134c32f6\n".encode() + data, sender)
            elif question.startswith(b"OXOS-MEMW ") and len(tokens) == 3:
                address, value = int(tokens[1], 16), int(tokens[2], 16)
                if address & 3 or address >= 0x80000000:
                    server.sendto(b"OXOS-MEMW error not an aligned writable word below 0x80000000", sender)
                else:
                    old = struct.unpack_from("<I", memory, address - 0x10000)[0]
                    struct.pack_into("<I", memory, address - 0x10000, value)
                    server.sendto(f"OXOS-MEMW at={address:08x} old={old:08x} new={value:08x}".encode(), sender)


    serving_memory = threading.Thread(target=serve_memory, daemon=True)
    serving_memory.start()
    memory_client = xodk.DebuggerMemory("127.0.0.1", server.getsockname()[1], timeout=0.5)
    check(memory_client.read(0x10000, 16) == bytes(memory[:16]), "OXOS-MEM? reads the bytes after the header, past a late answer")
    check(memory_client.read(0x80000000, 16) == b"", "OXOS-MEM? stops at an unreadable page with len=0")
    check(memory_client.write(0x10004, 0x12345678) == 0 and memory_client.read(0x10004, 4) == struct.pack("<I", 0x12345678),
          "OXOS-MEMW writes a word and returns its old value")
    try:
        memory_client.write(0x80000000, 1)
        refused = False
    except ConnectionError:
        refused = True
    check(refused, "OXOS-MEMW reports the debugger's error line")
    memory_client.close()
    serving.clear()
    serving_memory.join(timeout=2)

# The memory service's ring read: events checked against their sequence and check byte; a torn event read again once,
# and counted lost when it still fails.
ring_events = bytearray(4 * 32)
for index in range(4):
    xodk.PROFILE_EVENT.pack_into(ring_events, index * 32, 0, index + 1, 7, 0, 4, (index + 1) & 0xFF, 0, index)


class TornRing:
    def __init__(self, always):
        self.always, self.reads = always, 0

    def read(self, address, length):
        data = bytearray(ring_events[address - 0x1000:address - 0x1000 + length])
        torn = 0x1000 + 2 * 32 + 8 - address  # event 2's sequence byte
        if 0 <= torn < length and (self.always or self.reads == 0):
            data[torn] ^= 0xFF
        self.reads += 1
        return bytes(data)


state = {"capacity": 4, "ring": 0x1000, "written": 4}
events_read, _, lost = xodk.profile_mem_events(TornRing(False), state)
check([event["sequence"] for event in events_read] == [1, 2, 3, 4] and lost == 0,
      "profile memory events: a torn event is read again once")
events_lost, _, lost = xodk.profile_mem_events(TornRing(True), state)
check([event["sequence"] for event in events_lost] == [1, 2, 4] and lost == 1,
      "profile memory events: an event that stays bad is counted lost")

# The frame budget: over-budget frames and the longest run of them, percentiles, a histogram in 1 ms buckets, and the
# default budget from the START event's refresh rate (60 Hz in millihertz).
budget_capture = {"format": "xodk-profile", "version": 1, "cyclesPerSecond": 1000 * million, "names": [""],
                  "events": [[1, 0, 7, 1, 0, 1000 * million, 60000]] +
                            [[number + 2, time_ * million, 7, 6, 0, number, 0]
                             for number, time_ in enumerate((0, 10, 20, 40, 45, 60))]}
budget_frames = xodk.profile_report_data(budget_capture, budget_ms=12)["frames"]
check(budget_frames["budgetMs"] == 12.0 and abs(budget_frames["averageMilliseconds"] - 12.0) < 1e-9
      and abs(budget_frames["p50Milliseconds"] - 10.0) < 1e-9 and abs(budget_frames["p90Milliseconds"] - 18.0) < 1e-9
      and abs(budget_frames["p95Milliseconds"] - 19.0) < 1e-9 and abs(budget_frames["p99Milliseconds"] - 19.8) < 1e-9
      and budget_frames["overBudget"] == 2 and budget_frames["longestOverBudgetRun"] == 1
      and len(budget_frames["histogram"]) == 21 and budget_frames["histogram"][5] == 1 and budget_frames["histogram"][10] == 2
      and budget_frames["histogram"][15] == 1 and budget_frames["histogram"][20] == 1
      and abs(budget_frames["longestMilliseconds"] - 20.0) < 1e-9,
      f"profile report: budget, percentiles, over-budget frames and the histogram ({budget_frames})")
check(xodk.profile_report_data(budget_capture)["frames"]["budgetMs"] == 16.7,
      f"profile report: the budget from the START event's refresh rate ({xodk.profile_report_data(budget_capture)['frames']['budgetMs']})")
# The budget is the title's own target, never a fixed 60 fps: --budget takes milliseconds or a frame rate; the title's
# SetFrameBudget (FRAME_BUDGET events, the latest wins, 0 going back to the display's) comes before the display's rate;
# the report says where its budget came from, and the over-budget count follows the budget.
check(xodk.profile_parse_budget("33.3") == 33.3 and xodk.profile_parse_budget("33.3ms") == 33.3
      and xodk.profile_parse_budget("30fps") == 33.33 and xodk.profile_parse_budget("50Hz") == 20.0,
      "profile budget: --budget takes 33.3, 33.3ms, 30fps and 50hz")
for bad in ("fast", "0", "-5", "30 frames"):
    try:
        xodk.profile_parse_budget(bad)
        check(False, f"profile budget: --budget {bad!r} is refused")
    except argparse.ArgumentTypeError:
        pass
titled_capture = json.loads(json.dumps(budget_capture))
titled_capture["events"].insert(1, [90, 0, 7, xodk.PROFILE_FRAME_BUDGET_EVENT, 0, 33300, 0])
check(xodk.profile_budget(titled_capture["events"]) == (33.3, "set by the title")
      and xodk.profile_budget(budget_capture["events"]) == (16.7, "the display's 60 Hz")
      and xodk.profile_budget(titled_capture["events"] + [[91, 1, 7, xodk.PROFILE_FRAME_BUDGET_EVENT, 0, 0, 0]]) == (16.7, "the display's 60 Hz")
      and xodk.profile_budget([], "576i") == (20.0, "the 576i video mode's 50 Hz")
      and xodk.profile_budget([]) == (16.7, "assumed: the capture holds no refresh rate"),
      f"profile budget: the title's, else the display's rate, else the video mode, else assumed ({xodk.profile_budget(titled_capture['events'])})")
titled_frames = xodk.profile_report_data(titled_capture)["frames"]
given_frames = xodk.profile_report_data(titled_capture, budget_ms=40)["frames"]
check(titled_frames["budgetMs"] == 33.3 and titled_frames["budgetSource"] == "set by the title" and titled_frames["overBudget"] == 0
      and given_frames["budgetMs"] == 40 and given_frames["budgetSource"] == "--budget"
      and xodk.profile_report_data(budget_capture)["frames"]["overBudget"] == 1,
      f"profile report: the title's budget judges its frames, and --budget wins over it ({titled_frames['budgetMs']}, {given_frames['budgetSource']})")
# A LOG event's value is its text's position in the ring and its length, and the text is read back from the ring even
# when the line wraps around its end; a line the ring overwrote reads back empty.
ring_wrap = b"0123456789abcdef"
check(xodk.profile_event_value({"type": xodk.PROFILE_LOG_EVENT, "value": (5 << 32) | 123}) == [123, 5]
      and xodk.profile_event_value({"type": xodk.PROFILE_LOG_EVENT, "value": ((5 << 32) | 0x80000000) - (1 << 64)}) == [0x80000000, 5],
      "profile log: an event's value splits into position and length")
check(xodk.profile_log_entry(ring_wrap, 16, 20, 10, 6) == "abcdef" and xodk.profile_log_entry(ring_wrap, 16, 20, 14, 4) == "ef01"
      and xodk.profile_log_entry(ring_wrap, 16, 20, 16, 4) == "0123" and xodk.profile_log_entry(ring_wrap, 16, 20, 3, 2) == ""
      and xodk.profile_log_entry(ring_wrap, 16, 20, 18, 4) == "",
      "profile log: text read from the ring across its end, and empty once overwritten")
# Vertical blank marks: frames by the number of blanks they spanned.
blank_capture = json.loads(json.dumps(budget_capture))
for index, blank_time in enumerate((5, 12, 25, 30, 50)):
    blank_capture["events"].append([100 + index, blank_time * million, 7, xodk.PROFILE_VBLANK_EVENT, 0, 0, 0])
blank_frames = xodk.profile_report_data(blank_capture, budget_ms=12)["frames"]
check(blank_frames["blanks"] == [1, 3, 1], f"profile report: frames by vertical blanks spanned ({blank_frames['blanks']})")
# A streaming capture's gaps: the report names them rather than treating them as an error.
gapped = json.loads(json.dumps(capture))
gapped["gaps"] = [[10, 20], [30, 30]]
check(xodk.profile_report_data(gapped)["gaps"] == [[10, 20], [30, 30]], "profile report: streaming gaps are reported")
# The exact S3 datagrams from OXOS's console: an OXOS-PMC info line, and a 5-record OXOS-SAMPLES datagram with pmc=1
# (flags 0x0c on the first record, 0x04 after; two delta words after the 28-byte header).
pmc_info = xodk.PmcControl.__new__(xodk.PmcControl)
parsed_pmc = pmc_info.parse("OXOS-PMC on sel0=004300c0 sel1=00030079 c0=0000000000046c78 c1=00000000000b28dd tsc=0000000989251eb8")
check(parsed_pmc == {"on": True, "sel0": 0x004300C0, "sel1": 0x00030079, "c0": 0x46C78, "c1": 0xB28DD, "tsc": 0x989251EB8},
      f"profile counters: the OXOS-PMC info line parses ({parsed_pmc})")
s3_header = b"OXOS-SAMPLES from=5155 next=5160 dropped=0 size=36 pmc=1\n"
s3_match = xodk.SAMPLE_HEADER.match(s3_header)
# The records OXOS decoded from its console datagram: flags 0x0c then 0x04, and the deltas per tick.
s3_deltas_expected = [[0, 0], [542597, 733673], [378314, 733673], [458541, 733856], [395730, 733203]]
s3_records = [xodk.SAMPLE.pack(5155 + index, 0x7BB31, 0xD007B390, 0xD007B41C, 0xD0017EB8, 0, 0, 0, 0x0C if index == 0 else 0x04)
              + struct.pack("<II", *delta) for index, delta in enumerate(s3_deltas_expected)]
s3_table = xodk.CodeFrames()
_, s3_samples, _, s3_deltas = xodk.profile_cpu_stacks(s3_records, code, 0, s3_table, scanned=False, pmc=True)
check(s3_match and s3_match.group(4) == b"36" and s3_match.group(5) is None and s3_match.group(6) == b"1"
      and len(s3_samples) == 5 and s3_deltas == s3_deltas_expected,
      f"profile samples: the S3 pmc header and records parse ({s3_match.groups() if s3_match else None}, {s3_deltas})")
# The frame summary ring's records through OXOS-MEM?: field layout and old records that wrapped.
summary_ring = bytearray(xodk.PROFILE_FRAME_SUMMARY_BYTES * 4)
for index in range(4):
    xodk.PROFILE_FRAME_SUMMARY.pack_into(summary_ring, index * 64, 1000 + index, index + 1, 10 * (index + 1), 16 * (index + 1),
                                         2 * (index + 1), 3 * (index + 1), 10, 5000 + index, index % 2, 0, 0, 0, 0, 0, 0)


class SummaryMemory:
    def read(self, address, length):
        return bytes(summary_ring[address - 0x2000:address - 0x2000 + length])


summaries = xodk.profile_frame_summaries(SummaryMemory(), {"frameSummarySlots": 4, "frameSummaryWritten": 4, "frameSummaries": 0x2000})
check([record["frame"] for record in summaries] == [1, 2, 3, 4] and summaries[2]["frameCycles"] == 48
      and summaries[2]["waitCycles"] == 6 and summaries[2]["gpuNanoseconds"] == 9 and summaries[2]["draws"] == 10
      and summaries[2]["freeMemory"] == 5002 and summaries[2]["flags"] == 0 and summaries[2]["eventIndex"] == 30
      and xodk.profile_frame_summaries(SummaryMemory(), {"frameSummarySlots": 4, "frameSummaryWritten": 4, "frameSummaries": 0x2000}, first=2)[0]["frame"] == 3,
      f"profile frame summaries: records unpacked and read from an index ({summaries})")
# A span's value (Scope::SetValue, written in SCOPE_END): summed per span name in the report.
valued = json.loads(json.dumps(capture))
for event in valued["events"]:
    if event[0] == 5:  # inner's SCOPE_END
        event[5] = 42
valued_report = xodk.profile_report_data(valued)
check(valued_report["spans"]["inner"].get("value") == 42 and valued_report["spans"]["outer"].get("value", 0) == 0,
      f"profile report: span values summed by name ({valued_report['spans']})")
# Blocking waits (BLOCK_BEGIN and BLOCK_END): paired per thread, with the stack copied at the start attributed as the
# call site, and reported by kind, call site, object and thread.
blocked = json.loads(json.dumps(lined))
blocked["events"].append([60, 5 * million, 7, 26, 0xDEADBEEF, 2, 0])
blocked["events"].append([61, 9 * million, 7, 27, 0xDEADBEEF, 0, 0])
blocks = xodk.profile_report_data(blocked)["blocks"]
check(blocks["count"] == 1 and abs(blocks["longest"] - 4.0) < 1e-9 and blocks["byKind"]["sleep"]["calls"] == 1
      and blocks["bySite"][0]["site"] == "KeepBuffer (main.cpp:120)" and blocks["bySite"][0]["stack"][0].startswith("KeepBuffer")
      and blocks["byObject"][0]["object"] == "0xdeadbeef" and blocks["byObject"][0]["kind"] == "sleep"
      and blocks["byThread"][0]["thread"] == "thread 00000007",
      f"profile report: blocking waits by kind, call site, object and thread ({blocks})")
# The thread names NameThread recorded: in the report's map, the CPU thread table and its line rows; two threads with one
# name get their ids after it.
named = json.loads(json.dumps(capture))
named["threads"] = [[7, "main"], [9, "worker"]]
named_report = xodk.profile_report_data(named)
check(named_report.get("threadNames") == {"00000007": "main", "00000009": "worker"} and named_report["cpu"]["threads"] == {"main": 2}
      and named["threads"] == [[7, "main"], [9, "worker"]],
      f"profile report: thread names from NameThread ({named_report.get('threadNames')}, {named_report['cpu']['threads']})")
shared = json.loads(json.dumps(capture))
shared["threads"] = [[7, "same"], [9, "same"]]
shared_report = xodk.profile_report_data(shared)
check(shared_report["cpu"]["threads"] == {"same (00000007)": 2}, f"profile report: two threads with one name are told apart ({shared_report['cpu']['threads']})")
# OXOS-THREADS? (contract C4a): the exact 749-byte answer from oxos_gdb 1.2.3 (8 threads, the idle one first with no
# start), paged by FROM until count=0, and name merging with the capture's thread table: NameThread names win, an unnamed
# thread takes its start routine's symbol from the title's code or the kernel's, else its address; switches and kernel
# milliseconds are the end snapshot minus the start one.
threads_answer = bytes.fromhex(
    "4f584f532d544852454144532066726f6d3d30206e6578743d3820636f756e743d38207473633d3030303030303034356433323734636620"
    "73776974636865733d31313630380a743d38303034323230382073746174653d32207072693d302073773d35313232206b74696d653d3131"
    "37353720776169743d3020737461636b3d38303034383031302d38303034353031300a743d64303030343535382073746174653d35207072"
    "693d312073773d32206b74696d653d3020776169743d302073746172743d383030313166383320737461636b3d64303031653030302d6430"
    "3031623030300a743d64303032396264382073746174653d31207072693d382073773d34333137206b74696d653d3720776169743d302073"
    "746172743d303030303030303020737461636b3d64303033623030302d64303033373030300a743d64303031376562382073746174653d32"
    "207072693d392073773d31313730206b74696d653d3737343320776169743d302073746172743d303030366663353020737461636b3d6430"
    "3037633030302d64303033633030300a743d64303031386562382073746174653d35207072693d382073773d3134206b74696d653d302077"
    "6169743d302073746172743d303030366633383020737461636b3d64303039643030302d64303037643030300a743d643030313863353820"
    "73746174653d35207072693d392073773d333034206b74696d653d3020776169743d302073746172743d303030396561333020737461636b"
    "3d64303032323030302d64303031663030300a743d64303031383935382073746174653d35207072693d382073773d3133206b74696d653d"
    "313720776169743d342073746172743d303030366633383020737461636b3d64303062653030302d64303039653030300a743d6430303138"
    "3731382073746174653d35207072693d382073773d31206b74696d653d3020776169743d302073746172743d303030366633383020737461"
    "636b3d64303064663030302d64303062663030300a")
thread_lines = threads_answer.split(b"\n")[1:-1]


def serve_threads(answer_for):
    server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    server.bind(("127.0.0.1", 0))
    server.settimeout(0.2)
    stop = threading.Event()
    asked = []

    def loop():
        while not stop.is_set():
            try:
                question, sender = server.recvfrom(128)
            except OSError:
                continue
            asked.append(question)
            server.sendto(answer_for(question.decode()), sender)

    thread = threading.Thread(target=loop, daemon=True)
    thread.start()
    return server, stop, thread, asked


def threads_page(pages):
    def answer_for(question):
        position = int(question.split()[-1])
        following, lines = pages.get(position, (position, []))
        header = f"OXOS-THREADS from={position} next={following} count={len(lines)} tsc=000000045d3274cf switches=11608\n".encode()
        return header + b"".join(line + b"\n" for line in lines)

    return answer_for


server, stop, thread, asked = serve_threads(threads_page({0: (8, thread_lines)}))
try:
    listed = xodk.debugger_threads("127.0.0.1", server.getsockname()[1], timeout=0.5)
finally:
    stop.set()
    server.close()
    thread.join(2)
t = listed["threads"]
check(len(thread_lines) == 8 and len(t) == 8 and listed["tsc"] == 0x45D3274CF and listed["switches"] == 11608
      and t[0]["thread"] == 0x80042208 and t[0]["state"] == 2 and t[0]["priority"] == 0 and t[0]["switches"] == 5122
      and t[0]["kernelTime"] == 11757 and t[0]["wait"] == 0 and t[0]["start"] is None
      and t[0]["stackBase"] == 0x80048010 and t[0]["stackLimit"] == 0x80045010
      and t[1]["thread"] == 0xD0004558 and t[1]["state"] == 5 and t[1]["start"] == 0x80011F83
      and t[2]["start"] == 0 and t[3]["start"] == 0x6FC50 and t[6]["wait"] == 4
      and asked == [b"OXOS-THREADS? 0", b"OXOS-THREADS? 8"],
      f"debugger threads: the oxos_gdb 1.2.3 answer ({len(t)} threads, {listed['tsc']:x}, {asked})")
server, stop, thread, asked = serve_threads(threads_page({0: (4, thread_lines[:4]), 4: (8, thread_lines[4:])}))
try:
    paged = xodk.debugger_threads("127.0.0.1", server.getsockname()[1], timeout=0.5)
finally:
    stop.set()
    server.close()
    thread.join(2)
check([entry["thread"] for entry in paged["threads"]] == [entry["thread"] for entry in t]
      and asked == [b"OXOS-THREADS? 0", b"OXOS-THREADS? 4", b"OXOS-THREADS? 8"],
      f"debugger threads: pages followed by next until count=0 ({asked})")


class StubCode:
    def in_code(self, address):
        return 0x80011000 <= address < 0x80020000

    def function_of(self, address):
        return "WorkerMain"


class StubSymbols:
    def lookup(self, address):
        return "xk::core::RunLoopThread" if 0x60000 <= address < 0x80000 else None


started = {"threads": [{"thread": 0x80042208, "switches": 5100, "kernelTime": 11700},
                       {"thread": 0xD0004558, "switches": 0, "kernelTime": 0}]}
merged = xodk.profile_merge_threads([[0x80042208, "main"], [0xDEADBEEF, "gone"]], started, listed, StubCode(), StubSymbols())
by_thread = {entry[0]: entry for entry in merged}
check(by_thread[0x80042208] == [0x80042208, "main", 2, 0, 22, 57]
      and by_thread[0xD0004558] == [0xD0004558, "WorkerMain", 5, 1, 2, 0]
      and by_thread[0xD0017EB8][1] == "xk::core::RunLoopThread"
      and by_thread[0xD0029BD8][1] == "thread d0029bd8"
      and by_thread[0xDEADBEEF] == [0xDEADBEEF, "gone", None, None, 0, 0] and len(merged) == 9
      and xodk.profile_merge_threads([[7, "a"]], None, None, StubCode()) == [[7, "a"]],
      f"profile merge threads: names from NameThread, the start routine's symbol or the address; deltas ({merged})")
# Thread switches (contract C4b): the exact 20-byte and 28-byte datagrams from oxos_gdb 1.2.3, the command/query exchange
# with a local debugger, and the report's CPU time, preemptions, ready time and subtraction of other threads' counters
# from a preempted span.
switch_plain = bytes.fromhex("4f584f532d53574954434845532066726f6d3d363931206e6578743d3639322064726f707065643d302073697a653d32300a"
                             "7f0771b40d00000048a10380b8bc01d002000008")
switch_pmc = bytes.fromhex("4f584f532d53574954434845532066726f6d3d31333839206e6578743d313339302064726f707065643d302073697a653d32380a"
                           "66cd9be10d00000048a10380b8bc01d0020000098a4b861589ab502c")
decoded_plain = xodk.decode_switch_answer(switch_plain)
decoded_pmc = xodk.decode_switch_answer(switch_pmc)
check(decoded_plain is not None and (decoded_plain["from"], decoded_plain["next"], decoded_plain["dropped"], decoded_plain["size"]) == (691, 692, 0, 20)
      and decoded_plain["records"] == [(0x0DB471077F, 0x8003A148, 0xD001BCB8, 2, 0, 0, 8, None, None)]
      and decoded_pmc is not None and (decoded_pmc["from"], decoded_pmc["next"], decoded_pmc["dropped"], decoded_pmc["size"]) == (1389, 1390, 0, 28)
      and decoded_pmc["records"] == [(0x0DE19BCD66, 0x8003A148, 0xD001BCB8, 2, 0, 0, 9, 0x15864B8A, 0x2C50AB89)],
      f"thread switches: the OXOS-SWITCHES datagrams decode ({decoded_plain}, {decoded_pmc})")

switch_server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
switch_server.bind(("127.0.0.1", 0))
switch_server.settimeout(0.05)
switch_stop = threading.Event()


def switch_debugger():
    while not switch_stop.is_set():
        try:
            question, sender = switch_server.recvfrom(256)
        except OSError:
            continue
        if question == b"OXOS-SWITCH start":
            switch_server.sendto(b"OXOS-SWITCH on size=20 ring=0/3276 next=0 taken=0 cycles=35\n", sender)
        elif question == b"OXOS-SWITCH stop":
            switch_server.sendto(b"OXOS-SWITCH off size=20 ring=1/3276 next=1 taken=1 cycles=35\n", sender)
        elif question == b"OXOS-SWITCHES?":
            switch_server.sendto(switch_plain, sender)
        elif question == b"OXOS-SWITCHES? 692":
            switch_server.sendto(b"OXOS-SWITCHES from=692 next=692 dropped=0 size=20\n", sender)


switch_thread = threading.Thread(target=switch_debugger, daemon=True)
switch_thread.start()
recorder = xodk.SwitchRecorder("127.0.0.1", switch_server.getsockname()[1])
switch_line = recorder.start()
for _ in range(200):
    if len(recorder.records) >= 1:
        break
    time.sleep(0.01)
stop_line = recorder.stop()
switch_stop.set()
switch_thread.join(2)
switch_server.close()
check(switch_line is not None and switch_line.split()[1:2] == ["on"] and len(recorder.records) == 1
      and recorder.records[0] == (0x0DB471077F, 0x8003A148, 0xD001BCB8, 2, 0, 0, 8, None, None)
      and recorder.dropped == 0 and recorder.position == 692 and stop_line is not None and stop_line.split()[1:2] == ["off"],
      f"thread switches: start, read on a thread of its own, stop ({switch_line!r}, {stop_line!r}, {recorder.records})")

switch_capture = {
    "format": "xodk-profile", "version": 1, "cyclesPerSecond": 1000 * million, "names": ["", "work", "other"],
    "events": [
        [1, 0, 0x2, 2, 1, 0, 0],
        [2, 10 * million, 0x2, 3, 1, 0, 0],
        [3, 10 * million, 0x3, 2, 2, 0, 0],
        [4, 10 * million + 1000, 0x2, 25, 1, [1000, 900], 0],
        [5, 20 * million, 0x3, 3, 2, 0, 0],
    ],
    "threads": [[0x100, "thread 00000100", 2, 0, 10, 5], [0x2, "main", 2, 8, 50, 20], [0x3, "worker", 5, 8, 20, 3]],
    "switches": [
        [0, 0x100, 0x2, 2, 0, 1000, 100],
        [4 * million, 0x2, 0x3, 1, 0, 1400, 500],
        [6 * million, 0x3, 0x2, 1, 0, 1600, 520],
        [10 * million, 0x2, 0x3, 1, 0, 2000, 900],
        [12 * million, 0x3, 0x100, 5, 6, 2200, 1000],
        [14 * million, 0x100, 0x2, 2, 0, 2200, 1000],
    ],
    "pmc": {"events": ["DCU_LINES_IN", "L2_LINES_IN"], "totals": [1000, 900], "seconds": 0.02},
}
switched_report = xodk.profile_report_data(switch_capture)
switch_data = switched_report.get("switches") or {}
switch_cpu = {entry["thread"]: entry for entry in switch_data.get("cpu", [])}
switch_pairs = [(entry["from"], entry["to"], entry["count"], entry["milliseconds"]) for entry in switch_data.get("preemptions", [])]
switch_ready = {entry["thread"]: entry["milliseconds"] for entry in switch_data.get("ready", [])}
span_counters = switched_report["cpu"].get("counters", {})
check(switch_data.get("count") == 6 and switch_cpu.get("main", {}).get("milliseconds") == 14
      and switch_cpu.get("worker", {}).get("milliseconds") == 4 and switch_cpu.get("idle", {}).get("milliseconds") == 2
      and abs(switch_cpu.get("main", {}).get("share", 0) - 0.7) < 1e-9
      and switch_pairs == [("main", "worker", 2, 4.0), ("worker", "main", 1, 4.0)]
      and switch_ready == {"main": 6, "worker": 4}
      and span_counters.get("spans", {}).get("work", {}).get("total") == [800, 880]
      and span_counters.get("spanPreemptionsSubtracted") == 1,
      f"profile switches: CPU time, preemptions, ready time and preempted span counters ({switch_data}, {span_counters.get('spans')})")
plain_capture = json.loads(json.dumps(switch_capture))
plain_capture.pop("pmc")
plain_capture["switches"] = [entry[:5] for entry in plain_capture["switches"]]
plain_report = xodk.profile_report_data(plain_capture)
check({entry["thread"]: entry["milliseconds"] for entry in plain_report["switches"]["cpu"]} == {"main": 14, "worker": 4, "idle": 2}
      and "counters" not in plain_report["cpu"],
      f"profile switches: records without counter snapshots ({plain_report['switches']['cpu']})")
# OXOS-MEMORY? (contract C6): the exact xemu line from OXOS, key=value tokens parsed as integers.
memory_answer = bytes.fromhex(
    "4f584f532d4d454d4f525920746f74616c3d313633383420667265653d3135373831206b65726e656c3d31303620657874656e73696f6e733d333420"
    "657874656e73696f6e5f72696e67733d352063616368653d313620706f6f6c3d3520737461636b733d373720696d6167653d3430207669727475616c"
    "3d313620636f6e746967756f75733d3430322073797374656d3d3434207469746c655f706167657461626c65733d3120756e6c69737465643d3020"
    "73617665645f646973706c61793d333031")
memory_server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
memory_server.bind(("127.0.0.1", 0))
memory_server.settimeout(2)


def answer_memory():
    try:
        question, sender = memory_server.recvfrom(128)
    except OSError:
        return
    if question == b"OXOS-MEMORY?":
        memory_server.sendto(memory_answer, sender)


memory_thread = threading.Thread(target=answer_memory)
memory_thread.start()
parsed_memory = xodk.debugger_memory("127.0.0.1", memory_server.getsockname()[1], timeout=1.0)
memory_thread.join(3)
memory_server.close()
check(parsed_memory.get("total") == 16384 and parsed_memory.get("free") == 15781 and parsed_memory.get("kernel") == 106
      and parsed_memory.get("extensions") == 34 and parsed_memory.get("extension_rings") == 5
      and parsed_memory.get("saved_display") == 301 and memory_answer.decode().startswith("OXOS-MEMORY total=16384"),
      f"profile memory: OXOS-MEMORY? parsed ({parsed_memory})")

# Memory snapshots and the resource snapshots of one capture: the memory map, its change, the free-block histograms,
# the snapshot diff, and the OXOS-MEMORY? blocks when the debugger gave them.
snapshot_capture = {
    "format": "xodk-profile", "version": 1, "cyclesPerSecond": 1000 * million,
    "names": ["", "OpenGL", "texture", "buffer", "renderbuffer"],
    "events": [
        [1, 0, 7, 15, 1, 2, 1], [2, 0, 7, 16, 2, 100 + 3 * 2 ** 32, 1], [3, 0, 7, 17, 0, [64, 64, 1, 0x8058], 1],
        [4, 0, 7, 16, 3, 200 + 4 * 2 ** 32, 1],
        [5, 10 * million, 7, 15, 1, 3, 2], [6, 10 * million, 7, 16, 2, 150 + 3 * 2 ** 32, 1],
        [7, 10 * million, 7, 16, 3, 50 + 4 * 2 ** 32, 1], [8, 10 * million, 7, 16, 4, 25 + 5 * 2 ** 32, 1],
    ],
    "memorySnapshots": [
        {"time": 1 * million, "snapshot": 1, "frame": 1, "titleImageBytes": 4096, "heapUsedBytes": 1000, "heapFreeBytes": 500,
         "heapLargestFreeBytes": 300, "heapFreeBlocks": 4, "gpuHeapUsedBytes": 200, "gpuHeapReservedBytes": 400,
         "gpuHeapLargestFreeBytes": 150, "gpuHeapAllocations": 2, "gpuHeapRegions": 1, "profilerBytes": 100,
         "freeMemoryBytes": 10000, "totalMemoryBytes": 16384, "heapHistogram": [1, 2, 1, 0, 0, 0, 0, 0],
         "gpuHistogram": [0, 0, 1, 0, 0, 0, 0, 0]},
        {"time": 9 * million, "snapshot": 2, "frame": 10, "titleImageBytes": 4096, "heapUsedBytes": 1200, "heapFreeBytes": 300,
         "heapLargestFreeBytes": 200, "heapFreeBlocks": 3, "gpuHeapUsedBytes": 250, "gpuHeapReservedBytes": 400,
         "gpuHeapLargestFreeBytes": 100, "gpuHeapAllocations": 3, "gpuHeapRegions": 1, "profilerBytes": 100,
         "freeMemoryBytes": 9700, "totalMemoryBytes": 16384, "heapHistogram": [0, 1, 2, 0, 0, 0, 0, 0],
         "gpuHistogram": [0, 1, 0, 0, 0, 0, 0, 0]},
    ],
}
snapshot_report = xodk.profile_report_data(snapshot_capture)
memory_map = snapshot_report["memoryMap"]
blocks = {block["name"]: block["bytes"] for block in memory_map["blocks"]}
check(blocks == {"free": 9700, "title image": 4096, "heap used": 1100, "profiler": 100, "GPU memory": 400,
                 "kernel and extensions": 988}
      and memory_map["at"] == 9.0 and memory_map["resourcesByKind"]["texture"] == {"count": 1, "bytes": 150}
      and memory_map["resourcesByKind"]["renderbuffer"] == {"count": 1, "bytes": 25}
      and memory_map["fragmentation"]["heap"]["histogram"] == [0, 1, 2, 0, 0, 0, 0, 0]
      and memory_map["fragmentation"]["gpu"]["freeBlocks"] == 1
      and memory_map["change"]["details"]["heapUsedBytes"] == 200 and memory_map["change"]["details"]["freeBytes"] == -300
      and memory_map["change"]["blocks"]["free"] == -300,
      f"profile memory map: blocks, details, histograms and the change over the capture ({memory_map})")
diff = snapshot_report["snapshotDiff"]["resources"]
check([(entry["kind"], entry["bytes"]) for entry in diff["added"]] == [("renderbuffer", 25)]
      and diff["removed"] == [] and [(entry["kind"], entry["deltaBytes"]) for entry in diff["grown"]] == [("texture", 50)]
      and diff["grownBytes"] == 50, f"profile snapshot diff: resources added, removed and grown ({diff})")
with_oxos = json.loads(json.dumps(snapshot_capture))
with_oxos["oxosMemory"] = {"total": 4, "free": 1, "kernel": 1, "extensions": 1, "extension_rings": 0, "image": 0,
                           "virtual": 0, "title_pagetables": 0, "contiguous": 1, "unlisted": 0}
oxos_map = xodk.profile_report_data(with_oxos)["memoryMap"]
oxos_blocks = {block["name"]: block["bytes"] for block in oxos_map["blocks"]}
check(oxos_blocks == {"free": 4096, "kernel": 4096, "extensions": 4096, "GPU memory": 4096}
      and oxos_map["kernelAndExtensionsBytes"] == 8192 and oxos_map["oxos"]["total"] == 4,
      f"profile memory map: OXOS-MEMORY? blocks and the kernel and extensions share ({oxos_map})")

# Audio hardware counts and stream marks, and allocation churn counts and call sites.
audio_capture = json.loads(json.dumps(capture))
for name, value, time_, kind in (("audio voices in use", 3, 5.2 * million, 5), ("audio voices total", 256, 5.2 * million, 5),
                                 ("audio stream buffered ms", 40, 5.2 * million, 5), ("audio dsp load", 120, 5.2 * million, 5),
                                 ("audio stream dry", 1, 6.2 * million, 4)):
    audio_capture["names"].append(name)
    audio_capture["events"].append([60 + len(audio_capture["events"]), time_, 7, kind, len(audio_capture["names"]) - 1, value, 0])
audio_report = xodk.profile_report_data(audio_capture)["audio"]
check(audio_report["voicesInUse"]["max"] == 3 and audio_report["voicesTotal"] == 256
      and audio_report["streamBufferedMilliseconds"]["max"] == 40 and audio_report["dspLoadPermille"]["max"] == 120
      and audio_report["dryMarks"] == 1, f"profile audio: voices, buffered ms, DSP load and dry marks ({audio_report})")
churn_capture = json.loads(json.dumps(lined))
for name, frames_values in (("allocations a frame", [2, 3]), ("frees a frame", [1, 2]),
                            ("allocated bytes a frame", [100, 60]), ("freed bytes a frame", [50, 40])):
    churn_capture["names"].append(name)
    for index, value in enumerate(frames_values):
        churn_capture["events"].append([80 + len(churn_capture["events"]), (14 + index) * million, 7, 5,
                                        len(churn_capture["names"]) - 1, value, 0])
churn_capture["allocations"]["churn"] = [[5, 160, 3, 90, 1]]
churn = xodk.profile_report_data(churn_capture)["allocations"]["churn"]
check(churn["frames"] == 2 and churn["allocations"] == 5 and churn["frees"] == 3 and churn["bytesAllocated"] == 160
      and churn["bytesFreed"] == 90 and abs(churn["perFrame"]["allocations"] - 2.5) < 1e-9
      and churn["bySite"][0]["site"] == "KeepBuffer (main.cpp:120)" and churn["bySite"][0]["allocations"] == 5
      and churn["bySite"][0]["bytes"] == 160 and churn["bySite"][0]["frees"] == 3,
      f"profile allocations: churn counts and call sites ({churn})")

# File calls' positions (FILE_OFFSET), seek distances within a file, throughput and device split.
file_capture = json.loads(json.dumps(capture))
for text in ("D:\\open", "D:\\read", "D:\\seek"):
    pass
file_capture["events"].extend([
    [41, 3.0 * million, 7, 18, 9, 0, 0], [42, 3.1 * million, 7, 19, 9, 0, 0], [43, 3.1 * million, 7, 28, 9, 0, 0],
    [44, 4.5 * million, 7, 28, 9, 4096, 1],
    [45, 4.8 * million, 7, 18, 9, 0, 3], [46, 5.0 * million, 7, 19, 9, 65536, 3], [47, 5.0 * million, 7, 28, 9, 65536, 3],
    [48, 5.2 * million, 7, 18, 9, 0, 1], [49, 5.3 * million, 7, 19, 9, 1024, 1], [50, 5.3 * million, 7, 28, 9, 66560, 1],
])
file_report = xodk.profile_report_data(file_capture)["files"]
file_entry = file_report["byPath"]["D:\\data.bin"]
check(file_entry["device"] == "disc" and file_entry["seekDistanceBytes"] == 61440 and file_entry["largestSeekBytes"] == 61440
      and abs(file_entry["readBytesPerSecond"] - 5120 / 0.6 * 1000) < 1e-3
      and file_report["byDevice"]["disc"]["seekDistanceBytes"] == 61440
      and xodk.profile_path_device("D:\\x") == "disc" and xodk.profile_path_device("E:\\x") == "hard disk"
      and xodk.profile_path_device("X:\\x") == "cache" and xodk.profile_path_device("\\Device\\Harddisk0\\Partition4\\x") == "cache",
      f"profile files: positions, seek distance, throughput and devices ({file_entry}, {file_report.get('byDevice')})")
# OXOS-LOGTIMES? (contract C5): the exact console answer from OXOS (10 marks), paged to an empty page, and the pieces
# of text read over OXOS-LOG? at the marked positions in a time window.
logtimes_answer = bytes.fromhex(
    "4f584f532d4c4f4754494d45532066726f6d3d30206e6578743d31302064726f707065643d302073697a653d31320a"
    "0000000054785533010000002f0000000e184937010000006200000002167f410100000094000000c7d98a4101000000"
    "c2000000fe748b4101000000dc0000002eeb8b4101000000f70000009caa17440100000039010000d2d7864501000000"
    "51010000a3ea4b490100000064010000c412dfcd02000000")
log_server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
log_server.bind(("127.0.0.1", 0))
log_server.settimeout(0.05)
log_stop = threading.Event()


def serve_console_log():
    while not log_stop.is_set():
        try:
            question, sender = log_server.recvfrom(256)
        except OSError:
            continue
        if question == b"OXOS-LOGTIMES? 0":
            log_server.sendto(logtimes_answer, sender)
        elif question == b"OXOS-LOGTIMES? 10":
            log_server.sendto(b"OXOS-LOGTIMES from=10 next=10 dropped=0 size=12\n", sender)
        elif question == b"OXOS-LOG? 0":
            text = b"kernel: first line\n"
            log_server.sendto(f"OXOS-LOG from=0 next={len(text)} dropped=0\n".encode() + text, sender)
        elif question == b"OXOS-LOG? 47":
            text = b"kernel: second line\n"
            log_server.sendto(f"OXOS-LOG from=47 next={47 + len(text)} dropped=0\n".encode() + text, sender)


log_thread = threading.Thread(target=serve_console_log, daemon=True)
log_thread.start()
log_marks = xodk.debugger_logtimes("127.0.0.1", log_server.getsockname()[1], timeout=0.5)
console_lines = xodk.debugger_console_log("127.0.0.1", log_server.getsockname()[1],
                                          0x0000000133557854, 0x000000013749180E)
log_stop.set()
log_thread.join(2)
log_server.close()
check(log_marks is not None and len(log_marks) == 10 and log_marks[0] == {"position": 0, "time": 0x133557854}
      and log_marks[1] == {"position": 47, "time": 0x13749180E} and log_marks[-1] == {"position": 356, "time": 0x2CDDF12C4}
      and console_lines == [[0x133557854, "kernel: first line"], [0x13749180E, "kernel: second line"]],
      f"profile log times: OXOS-LOGTIMES marks and the text at their positions ({log_marks}, {console_lines})")
# Pass/fail limits: max frame, p99, frames over budget, span average inclusive ms/frame, counter last value.
class CheckLimits:
    def __init__(self, max_frame_ms=None, p99_ms=None, max_over_budget=None, span=None, counter=None):
        self.max_frame_ms, self.p99_ms, self.max_over_budget = max_frame_ms, p99_ms, max_over_budget
        self.span, self.counter = span or [], counter or []


check(xodk.profile_check_failures(report, CheckLimits(10, 10, 0, ["inner=3"], ["n=4"])) == [],
      "profile check: limits that pass give no failures")
check_failures = xodk.profile_check_failures(report, CheckLimits(9, 9, 0, ["inner=2", "missing=1"], ["n=3", "nope=1"]))
check([item["limit"] for item in check_failures] == ["max-frame-ms", "p99-ms", "span", "span", "counter", "counter"]
      and check_failures[0]["actual"] == 10 and check_failures[2]["name"] == "inner" and check_failures[2]["actual"] == 3
      and check_failures[3]["actual"] is None and check_failures[4]["actual"] == 4,
      f"profile check: failed limits as JSON-ready dicts ({check_failures})")
check_file = pathlib.Path(tempfile.mkdtemp(prefix="xodk_check_")) / "check.xprof"
check_file.write_text(json.dumps(capture))
check_result = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(check_file), "--max-frame-ms", "5"],
                              capture_output=True, text=True, timeout=60)
check(check_result.returncode == 1 and json.loads(check_result.stdout)[0]["limit"] == "max-frame-ms"
      and subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(check_file), "--max-frame-ms", "10"],
                         capture_output=True, text=True, timeout=60).returncode == 0,
      f"profile check: exit status and JSON on standard output ({check_result.returncode}, {check_result.stdout.strip()})")
# Exports: Chrome trace events, speedscope sampled profiles and folded stacks.
chrome_export = json.loads(xodk.profile_export_chrome(capture))["traceEvents"]
chrome_meta = {entry["args"]["name"] for entry in chrome_export if entry.get("ph") == "M" and entry.get("name") == "thread_name"}
outer_begin = [entry for entry in chrome_export if entry.get("ph") == "B" and entry.get("name") == "outer" and entry["ts"] == 1000]
outer_end = [entry for entry in chrome_export if entry.get("ph") == "E" and entry.get("name") == "outer" and entry["ts"] == 6000]
swap_begin = [entry for entry in chrome_export if entry.get("ph") == "B" and entry.get("name") == "swap" and entry.get("cat") == "wait"]
count_event = [entry for entry in chrome_export if entry.get("ph") == "C" and entry.get("name") == "n"]
mark_event = [entry for entry in chrome_export if entry.get("ph") == "i" and entry.get("name") == "m"]
check(outer_begin and outer_end and outer_begin[0]["tid"] == outer_end[0]["tid"] and outer_begin[0]["ts"] == 1000
      and outer_end[0]["ts"] == 6000 and len(swap_begin) == 1 and swap_begin[0]["ts"] == 7000
      and count_event and count_event[0]["args"] == {"n": 4} and count_event[0]["ts"] == 10000
      and mark_event and mark_event[0]["ts"] == 10000 and "main thread" in chrome_meta and "thread 00000009" in chrome_meta,
      f"profile export: Chrome trace begin/end spans, waits, counters, marks and thread names ({len(chrome_export)} events)")
speedscope = json.loads(xodk.profile_export_speedscope(lined))
profiles = speedscope["profiles"]
frames_labels = [(frame["name"], frame.get("file"), frame.get("line")) for frame in speedscope["shared"]["frames"]]
check(len(profiles) == 1 and profiles[0]["type"] == "sampled" and profiles[0]["name"] == "main thread"
      and frames_labels == [("main", "main.cpp", 200), ("Work", "main.cpp", 30)]
      and profiles[0]["samples"] == [[0, 1], [0, 1]] and profiles[0]["weights"] == [1.0, 1.0]
      and profiles[0]["endValue"] == 2.0,
      f"profile export: speedscope sampled profiles, root-to-leaf stacks and source lines ({frames_labels}, {profiles})")
folded = xodk.profile_export_folded(lined)
check(folded == "main (main.cpp:200);Work (main.cpp:30) 2\n", f"profile export: folded stacks ({folded!r})")
# Automatic sample depth: after the first second, more than 5% scan-cut samples raise depth= to 32 or 64 KB.
depth_sampler = xodk.CpuSampler("127.0.0.1", 1, 1000, 16, scan=8, depth=0, auto_depth=True)
depth_sampler.tsc_khz = 1000  # 1,000 cycles a millisecond: the second is 1,000,000 cycles
depth_sampler.samples = [xodk.SAMPLE.pack(index * 10000, 0x1000, 0, 0, 7, 0, 0, 0, 0x01 if index < 6 else 0) for index in range(101)]
first_depth = depth_sampler.deeper_depth_needed()
depth_sampler.samples = [xodk.SAMPLE.pack(index * 10000, 0x1000, 0, 0, 7, 0, 0, 0, 0x01 if index < 5 else 0) for index in range(101)]
depth_sampler.auto_checked = False
depth_sampler.depth_pending = None
depth_sampler.samples = [xodk.SAMPLE.pack(index * 10000, 0x1000, 0, 0, 7, 0, 0, 0, 0x01 if index < 5 else 0) for index in range(101)]
second_depth = depth_sampler.deeper_depth_needed()
depth_sampler.auto_checked = False
depth_sampler.samples = [xodk.SAMPLE.pack(index * 10000, 0x1000, 0, 0, 7, 0, 0, 0, 0x01 if index < 10 else 0) for index in range(101)]
depth_sampler.depth = 32
third_depth = depth_sampler.deeper_depth_needed()
depth_sampler.socket.close()
check(first_depth == 32 and second_depth is None and third_depth == 64,
      f"automatic sample depth: over 5% cut raises depth to 32 then 64 KB ({first_depth}, {second_depth}, {third_depth})")
# Hardware counter comparisons: frame and per-span counter rows from the report's cpu.counters.
first_counter = json.loads(json.dumps(capture))
first_counter["pmc"] = {"events": ["DCU_LINES_IN", "L2_LINES_IN"], "totals": [10, 20], "seconds": 1.0}
first_counter["events"].append([70, 10 * million, 7, 24, 0, [10, 20], 2])
second_counter = json.loads(json.dumps(first_counter))
second_counter["pmc"]["totals"] = [20, 30]
second_counter["events"][-1][5] = [20, 30]
counter_rows = {row["name"]: (row["a"], row["b"]) for row in xodk.profile_compare_rows(
    xodk.profile_report_data(first_counter), xodk.profile_report_data(second_counter))
    if row["section"] == "hardware counters (per frame)"}
check(counter_rows == {"DCU_LINES_IN": (10, 20), "L2_LINES_IN": (20, 30)},
      f"profile compare: hardware counter rows per frame ({counter_rows})")
# The what-if switches: names, aliases and masks; the measurements' spread; the refusal to conclude when the baseline's
# spread is not smaller than the change; the table and the version 11 state block words.
switches_default = xodk.profile_what_if_switches([])
switches_picked = xodk.profile_what_if_switches(["w1", "skip", "W8", "one-combiner-stage"])
check([entry["mask"] for entry in switches_default] == [1 << bit for bit in range(8)]
      and [entry["id"] for entry in switches_picked] == ["W1", "W7", "W8", "W3"]
      and xodk.profile_what_if_switches(["all"])[7]["name"] == "blending-off",
      f"what-if switches: default all 8, names, aliases and ids ({[entry['id'] for entry in switches_picked]})")
records_base = [{"frameCycles": 16000, "waitCycles": 2000, "gpuNanoseconds": nanoseconds} for nanoseconds in (5_000_000, 5_100_000, 4_900_000)]
records_lower = [{"frameCycles": 12000, "waitCycles": 2000, "gpuNanoseconds": nanoseconds} for nanoseconds in (2_000_000, 2_050_000, 1_950_000)]
records_close = [{"frameCycles": 15900, "waitCycles": 2000, "gpuNanoseconds": nanoseconds} for nanoseconds in (5_050_000, 5_150_000, 4_950_000)]
base_measures = xodk.profile_what_if_measures(records_base, 1_000_000)
lower_measures = xodk.profile_what_if_measures(records_lower, 1_000_000)
close_measures = xodk.profile_what_if_measures(records_close, 1_000_000)
base_stats = base_measures["gpuMs"]
check(base_stats["frames"] == 3 and abs(base_stats["mean"] - 5.0) < 1e-9 and abs(base_stats["spread"] - 0.2) < 1e-9
      and abs(base_measures["cpuMs"]["mean"] - 14.0) < 1e-9 and abs(base_measures["frameMs"]["mean"] - 16.0) < 1e-9,
      f"what-if measures: GPU, CPU (frame minus waits) and frame means and spread ({base_measures})")
saves = xodk.profile_what_if_compare(base_measures, lower_measures)
noise = xodk.profile_what_if_compare(base_measures, close_measures)
check(saves["conclusion"] == "saves 3.00 ms GPU" and saves["conclusive"]["gpuMs"] and saves["reason"] is None
      and noise["conclusion"] is None and not noise["conclusive"]["gpuMs"] and "spread 0.20 ms" in noise["reason"],
      f"what-if compare: a conclusion above the baseline spread, none within it ({saves['conclusion']}, {noise['reason']})")
zero_gpu = xodk.profile_what_if_measures([{"frameCycles": 16000, "waitCycles": 2000, "gpuNanoseconds": 0}] * 3, 1_000_000)
no_gpu = xodk.profile_what_if_compare(zero_gpu, zero_gpu)
check(no_gpu["conclusion"] is None and "GPU time unavailable" in no_gpu["reason"],
      f"what-if compare: xemu's fixed time stamp gives no GPU conclusion ({no_gpu['reason']})")
what_if_result = {"frames": 3, "site": {"address": 0x11c88, "label": "main.cpp:45", "text": "main.cpp:45"},
                  "switches": [{"id": "W1", "name": "one-pixel-scissor", "mask": 1, "does": "scissor", "meaning": "fill",
                                "baseline": base_measures, "switched": lower_measures, **saves}],
                  "gpuAvailable": True}
table_text = "\n".join(xodk.profile_what_if_table(what_if_result))
check("5.00±0.20 -> 2.00±0.10" in table_text and "-3.00" in table_text and "saves 3.00 ms GPU" in table_text
      and "main.cpp:45 (0x00011c88)" in table_text and "W1 one-pixel-scissor" in table_text,
      f"what-if table: baseline against switch with spread and conclusion ({table_text.splitlines()[1]})")
state_bytes = bytearray(xodk.PROFILE_STATE.pack(xodk.PROFILE_STATE_MAGIC, 11, 32, 16, 0, 1, 0, 0, 0, 7, 1_000_000, 0, 0))
for size in (xodk.PROFILE_PICTURES.size, xodk.PROFILE_STACKS.size, xodk.PROFILE_THREADS.size, xodk.PROFILE_LOG.size,
             xodk.PROFILE_TRIGGER.size, xodk.PROFILE_FRAME_RING.size, xodk.PROFILE_DRAW_INTERVAL.size, xodk.PROFILE_PHASE6.size,
             xodk.PROFILE_FRAME_CHOICE.size):
    state_bytes.extend(bytes(size))
state_bytes.extend(xodk.PROFILE_WHAT_IF.pack(0x21, 0x11c88, 42))
check(len(state_bytes) == 216
      and xodk.read_profile_state(lambda address, length: bytes(state_bytes[address:address + length]), 0)
      == {**xodk.read_profile_state(lambda address, length: bytes(state_bytes[address:address + length]), 0),
          "whatIf": 0x21, "whatIfSite": 0x11c88, "whatIfActive": 42},
      "the version 11 state block's what-if words at offsets 204, 208 and 212")
struct.pack_into("<I", state_bytes, 4, 12)
state_bytes.extend(xodk.PROFILE_PUSH_BUFFER.pack(0x03c00000, 512 * 1024))
v12 = xodk.read_profile_state(lambda address, length: bytes(state_bytes[address:address + length]), 0)
check(len(state_bytes) == 224 and v12["version"] == 12 and v12["whatIf"] == 0x21 and v12["pushBufferBase"] == 0x03c00000
      and v12["pushBufferSize"] == 512 * 1024 and xodk.PROFILE_PUSH_BUFFER_BASE_OFFSET == 216
      and xodk.PROFILE_PUSH_BUFFER_SIZE_OFFSET == 220,
      f"the version 12 state block's push buffer base and size at offsets 216 and 220 ({v12.get('pushBufferBase'):#x})")

# The debugger's features: OXOS-FEATURES? in any token order, unknown keys ignored, the OXOS-SAMPLE info fallback,
# and no answer.
def feature_exchange(replies):
    asked = []

    def exchange(question, seconds):
        asked.append(question)
        return replies.get(question)

    return exchange, asked


# The exact datagram an oxos_gdb 1.2.3 answers OXOS-FEATURES? with: 47 bytes, no LF.
datagram = bytes.fromhex("4f584f532d4645415455524553206764623d312e322e332073616d706c653d31207473635f6b687a3d373333333333")
published = xodk.debugger_features("127.0.0.1", 2159, feature_exchange({xodk.FEATURES_QUESTION: datagram})[0])
check(published.version == "1.2.3" and published.values == {"gdb": "1.2.3", "sample": "1", "tsc_khz": "733333"}
      and datagram.decode() == "OXOS-FEATURES gdb=1.2.3 sample=1 tsc_khz=733333" and len(datagram) == 47,
      f"debugger features: the oxos_gdb 1.2.3 datagram ({published.values})")
exchange, asked = feature_exchange({xodk.FEATURES_QUESTION: b"OXOS-FEATURES tsc_khz=733333 sample=1 gdb=1.2.3 crlf=1\r\n"})
new = xodk.debugger_features("127.0.0.1", 2159, exchange)
check(new.version == "1.2.3" and new.supports("sample") and not new.supports("sample", 2) and not new.supports("mem")
      and new.tsc_khz() == 733333 and new.missing("sample", 1, "CPU samples") is None and asked == [xodk.FEATURES_QUESTION],
      f"debugger features: OXOS-FEATURES tokens in any order, unknown keys ignored ({new.values}, {asked})")
later = xodk.DebuggerFeatures(xodk.parse_features_line(
    b"OXOS-FEATURES gdb=1.2.3 sample=2 mem=2 pmc=0 threads=1 switch=1 logtimes=1 memory=1 irqs=1 tsc_khz=733333\n"), version="1.2.3")
missing = later.missing("pmc", 1, "hardware counters", "the debugger")
check(later.supports("sample", 2) and later.supports("mem", 2) and not later.supports("pmc", 1)
      and missing is not None and "oxos_gdb 1.2.3" in missing and "this oxos_gdb is 1.2.3" in missing,
      f"debugger features: a compiled-in feature that cannot work here (pmc=0) names the version needed ({missing!r})")
exchange, asked = feature_exchange({b"OXOS-SAMPLE info": b"OXOS-SAMPLE on hz=1000 words=16 mode=title size=32 ring=0 next=0 taken=0 idle=0 "
                                                         b"skipped=0 missed=0 tsc_khz=733333 cycles=0"})
old = xodk.debugger_features("127.0.0.1", 2159, exchange)
check(old.version is None and old.supports("sample", 1) and not old.supports("sample", 2)
      and old.missing("sample", 1, "CPU samples") is None
      and asked == [xodk.FEATURES_QUESTION] * 3 + [b"OXOS-SAMPLE info"],
      f"debugger features: an oxos_gdb 1.2.3 falls back to OXOS-SAMPLE info after three tries ({old.values}, {asked})")
exchange, asked = feature_exchange({})
none = xodk.debugger_features("127.0.0.1", 2159, exchange)
problem = none.missing("sample", 1, "CPU samples", "the debugger at 1.2.3.4:2159")
check(not none.supports("sample") and problem is not None and "oxos_gdb 1.2.3" in problem and "1.2.3.4:2159" in problem
      and asked == [xodk.FEATURES_QUESTION] * 3 + [b"OXOS-SAMPLE info"] * 3,
      f"debugger features: no answer names the version needed ({problem!r})")
check("no answer" in xodk.DebuggerFeatures().describe() and "CPU samples" in old.describe()
      and "hardware counters" not in later.describe() and "memory reads" in later.describe(),
      f"debugger features: doctor's description ({xodk.DebuggerFeatures().describe()!r}, {old.describe()!r}, {later.describe()!r})")

state = {"written": 6, "capacity": 4}
ring = bytearray(4 * xodk.PROFILE_EVENT.size)
for index in range(2, 6):
    sequence = index + 1 if index != 4 else 0
    xodk.PROFILE_EVENT.pack_into(ring, (index % 4) * xodk.PROFILE_EVENT.size, index * 10, sequence, 1, 0, 4, sequence & 0xFF, 0, index)
decoded = [event["value"] for event in xodk.decode_profile_ring(state, bytes(ring))]
check(decoded == [2, 3, 5], f"profile ring: the newest events in order, the one being written dropped ({decoded})")

status = xodk.parse_status_line("oxos_gdb name=a ip=1.2.3.4 port=2159 attached=1 peer=1.2.3.5 waiting=0 held=1 kernel=0.6.8 "
                                "title_id=584F0001 title_name=My%20Title title=\\Device\\Harddisk0\\Partition1\\XODK-DEV\\a b\\default.xbe")
check(status.get("held") == "1" and status.get("peer") == "1.2.3.5" and status.get("title_name") == "My Title"
      and status.get("title", "").endswith("a b\\default.xbe"), "the status line with peer, held and a title path with spaces")

# A copy of the tool on its own (VS Code's extension carried one without isonator.py) still runs its other commands.
with tempfile.TemporaryDirectory() as folder:
    shutil.copy(TOOL, folder)
    alone = subprocess.run([sys.executable, "-I", os.path.join(folder, "xodk.py"), "status", "--help"], capture_output=True, text=True, timeout=60)
    check(alone.returncode == 0, f"the tool runs without isonator.py beside it ({alone.stderr.strip()[-200:]})")

# The profiler's findings, verdict and presets: one rules table, capture quality first, xemu timings left out.
budget_report = xodk.profile_report_data(budget_capture, budget_ms=12)
check(budget_report["reportVersion"] == xodk.PROFILE_REPORT_VERSION
      and budget_report["verdict"]["status"] == "over_budget"
      and any(f["id"] == "over_budget" for f in budget_report["findings"])
      and all(f["id"] in xodk.PROFILE_FINDING_RULES for f in budget_report["findings"]),
      f"profile findings: verdict, report version and rule ids ({budget_report['verdict']['summary']})")
overwritten = json.loads(json.dumps(budget_capture))
overwritten["overwritten"] = 3
overwritten_report = xodk.profile_report_data(overwritten, budget_ms=12)
check(overwritten_report["findings"][0]["id"] == "ring_overflowed"
      and overwritten_report["findings"][0]["category"] == "capture"
      and overwritten_report["verdict"]["trust"] == "reduced",
      f"profile findings: capture quality prints before performance findings ({overwritten_report['findings'][0]['id']})")
xemu_capture = json.loads(json.dumps(budget_capture))
xemu_capture["isXemu"] = True
xemu_report = xodk.profile_report_data(xemu_capture, budget_ms=12)
check(xemu_report["verdict"]["status"] == "counts_only"
      and xemu_report["findings"][0]["id"] == "timings_from_xemu"
      and not any(f["id"] in ("over_budget", "hitches", "cpu_bound", "gpu_bound") for f in xemu_report["findings"]),
      f"profile findings: xemu reports counts and trust only ({[f['id'] for f in xemu_report['findings']]})")
summary_report = xodk.profile_report_summary(budget_report)
check(summary_report["reportVersion"] == 1 and summary_report["verdict"]["status"] == "over_budget"
      and "findings" in summary_report and len(summary_report["topSpans"]) <= 5 and len(summary_report["topFunctions"]) <= 5,
      "profile summary: verdict, quality, findings and top five tables")

import argparse
def preset_namespace(preset, **values):
    fields = {"capture_for": preset, "seconds": None, "draws": None, "samples": None, "sample_idle": None,
              "pictures": None, "allocations": None, "frame": None, "counters": None, "trigger_frame_ms": None}
    fields.update(values)
    return argparse.Namespace(**fields)
quick = xodk.profile_apply_preset(preset_namespace(None))
draws = xodk.profile_apply_preset(preset_namespace("draws"))
keep = xodk.profile_apply_preset(preset_namespace("draws", seconds=4.0, samples=250, draws=False))
check(quick.seconds == 5.0 and not quick.draws and quick.samples == 0
      and draws.seconds == 2.0 and draws.draws and draws.samples == 1000
      and keep.seconds == 4.0 and keep.samples == 250 and not keep.draws,
      f"profile presets: presets fill unset options and explicit options win ({draws.seconds}, {keep.seconds})")
memory = xodk.profile_apply_preset(preset_namespace("memory"))
hitch = xodk.profile_apply_preset(preset_namespace("hitch"))
check(memory.allocations and memory.seconds == 8.0 and hitch.frame == "after-trigger" and hitch.trigger_frame_ms == 25,
      "profile presets: memory and hitch defaults")
# A hitch is a frame of one and a half budgets, so a 30 fps title's ordinary frames do not trigger the capture.
hitch_at_30 = xodk.profile_apply_preset(preset_namespace("hitch", budget_ms=33.3))
hitch_explicit = xodk.profile_apply_preset(preset_namespace("hitch", budget_ms=33.3, trigger_frame_ms=40))
check(hitch_at_30.trigger_frame_ms == 50 and hitch_explicit.trigger_frame_ms == 40,
      f"profile presets: the hitch trigger follows --budget ({hitch_at_30.trigger_frame_ms}, {hitch_explicit.trigger_frame_ms})")
auto_reports = [
    {"verdict": {"status": "over_budget", "bottleneck": "gpu"}, "findings": [], "draws": {"count": 0}, "cpu": {"samples": 0}},
    {"verdict": {"status": "over_budget", "bottleneck": "cpu"}, "findings": [], "draws": {"count": 0}, "cpu": {"samples": 0}},
    {"verdict": {"status": "within_budget"}, "findings": [{"id": "hitches"}], "draws": {"count": 1}, "cpu": {"samples": 1}},
    {"verdict": {"status": "within_budget"}, "findings": [{"id": "leak", "category": "memory"}], "draws": {"count": 1}, "cpu": {"samples": 1}},
]
followups = [xodk.profile_auto_followup(item) for item in auto_reports]
check(followups == ["gpu", "draws", "hitch", "memory"], f"profile auto: the one follow-up a verdict calls for ({followups})")

# Documentation tests: the profiler guide (docs/profiler.md) and its pages stay in step with the tool.
sdk_root = pathlib.Path(__file__).resolve().parents[2] / "sdk"
profiler_docs = sdk_root / "docs" / "profiler"
help_text = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "capture", "--help"],
                           capture_output=True, text=True, timeout=60).stdout
help_options = set(re.findall(r"^\s{2}(?:-\w, )?(--[a-z][a-z0-9-]+)", help_text, re.M))
options_doc = (profiler_docs / "reference" / "capture_options.md").read_text()
documented_options = set(re.findall(r"^\| `(--[a-z][a-z0-9-]+)", options_doc, re.M))
check(help_options <= documented_options and documented_options <= help_options,
      f"profiler docs: every capture option is documented and no other ({sorted(help_options ^ documented_options)})")

report_doc = (profiler_docs / "reference" / "report_json.md").read_text()
schema_keys = set()
def collect_report_keys(value):
    if isinstance(value, dict):
        for key, child in value.items():
            schema_keys.add(key)
            collect_report_keys(child)
    elif isinstance(value, list):
        for child in value[:5]:
            collect_report_keys(child)
collect_report_keys(report)
collect_report_keys(budget_report)
collect_report_keys(overwritten_report)
data_values = {"(no span)", "D:\\data.bin", "inner", "outer", "main thread", "disc", "swap"}
missing_keys = sorted(key for key in schema_keys if key not in report_doc and key not in data_values)
doc_tokens = set(re.findall(r"`([A-Za-z][A-Za-z0-9_]+)`", report_doc))
tool_source = TOOL.read_text() + (TOOL.parents[2] / "tools" / "vscode_extension" / "src" / "profile_model.ts").read_text()
unknown_tokens = sorted(token for token in doc_tokens if token not in tool_source and token not in xodk.PROFILE_FINDING_RULES)
check(not missing_keys and not unknown_tokens,
      f"profiler docs: report JSON keys match the tool ({missing_keys[:8]}, {unknown_tokens[:8]})")

# The guide is one page. A heading's anchor is its text in lower case, punctuation dropped, spaces as hyphens.
guide_path = sdk_root / "docs" / "profiler.md"
guide_doc = guide_path.read_text()
guide_sections = {}
for part in re.split(r"^(?=#{2,3} )", guide_doc, flags=re.M)[1:]:
    heading, _, body = part.partition("\n")
    guide_sections[re.sub(r"[^a-z0-9 -]", "", heading.lstrip("# ").lower()).replace(" ", "-")] = body

findings_doc = (profiler_docs / "findings.md").read_text()
missing_findings = [rule_id for rule_id in xodk.PROFILE_FINDING_RULES if f"\n| `{rule_id}` | " not in findings_doc]
bad_rules = []
for rule_id, rule in xodk.PROFILE_FINDING_RULES.items():
    learn_page, _, learn_section = rule["learn"].partition("#")
    if not (sdk_root / learn_page).is_file() or (learn_section and learn_section not in guide_sections):
        bad_rules.append((rule_id, rule["learn"]))
    if learn_section and learn_page != "docs/profiler.md":
        bad_rules.append((rule_id, rule["learn"]))
    if rule.get("sample") and not (sdk_root / rule["sample"]).is_dir():
        bad_rules.append((rule_id, rule["sample"]))
check(not missing_findings and not bad_rules,
      f"profiler docs: every finding id has a table row and valid learn and sample links ({missing_findings[:5]}, {bad_rules[:3]})")
findings_check = subprocess.run([sys.executable, "-I", str(TOOL.parents[2] / "tools" / "generate_agent_findings.py"), "--check"],
                                capture_output=True, text=True, timeout=60)
check(findings_check.returncode == 0, f"profiler docs: both findings pages match the rules table ({findings_check.stderr.strip()})")

# Every feature has a short section in the guide that links a sample, and the guide stays one short page with pictures
# of the profile view. A section that shows a picture shows one that exists.
guide_features = ["frame-timeline", "spans", "cpu-sampling", "hardware-counters", "threads-and-waits", "draw-calls", "gpu-frame",
                  "nv2a-pipeline", "what-if", "memory", "file-io-and-hitches", "audio", "compare-and-check"]
guide_problems = []
for name in ["what-a-profiler-is", "how-you-use-it", "tools-and-features", "verdict-and-findings", "reference"] + guide_features:
    if name not in guide_sections:
        guide_problems.append(f"no section #{name}")
for name in guide_features:
    body = guide_sections.get(name, "")
    if "samples/perf_profiler/" not in body and "Every sample" not in body:
        guide_problems.append(f"#{name}: no sample link")
    if len(body.split()) > 170:
        guide_problems.append(f"#{name}: {len(body.split())} words")
if len(guide_doc.split()) > 2300:
    guide_problems.append(f"{len(guide_doc.split())} words")
guide_pictures = re.findall(r"!\[[^\]]+\]\(([^)]+\.png)\)", guide_doc)
if len(guide_pictures) < 9 or "images/profiler_view.png" not in guide_pictures:
    guide_problems.append(f"{len(guide_pictures)} pictures")
if any(len(line) > 120 for line in guide_doc.splitlines() if not line.startswith("|")):
    guide_problems.append("line longer than 120")
check(not guide_problems, f"profiler docs: the guide is one short page with a section, sample and pictures for the features ({guide_problems[:4]})")

# Every sample README walks the same six steps and shows the title and the profile view before and after the fix.
sample_steps = ["1. See the problem", "2. Capture it", "3. Read the verdict", "4. Find the cause", "5. Fix it", "6. Prove the fix"]
sample_problems = []
sample_readmes = sorted((sdk_root / "samples" / "perf_profiler").glob("*/README.md"))
for path in sample_readmes:
    text = path.read_text()
    name = path.parent.name
    if [line[3:].strip() for line in text.splitlines() if line.startswith("## ")] != sample_steps:
        sample_problems.append(f"{name}: steps")
    for picture in ("screenshot.png", "screenshot_fixed.png", "view_before.png", "view_after.png"):
        if f"]({picture})" not in text or not (path.parent / picture).is_file():
            sample_problems.append(f"{name}: {picture}")
    if "docs/profiler.md#" not in text or len(text.split()) > 800:
        sample_problems.append(f"{name}: guide link or {len(text.split())} words")
check(len(sample_readmes) == 8 and not sample_problems,
      f"profiler docs: every sample README has the six steps and its four pictures ({sample_problems[:4]})")

banned = re.compile(r"\b(new|recently|updated|now|added|newly)\b", re.I)
banned_hits = []
for path in [guide_path] + list(profiler_docs.rglob("*.md")) + sample_readmes + [sdk_root / "samples" / "perf_profiler" / "README.md"]:
    for number, line in enumerate(path.read_text().splitlines(), 1):
        match = banned.search(line)
        if match:
            banned_hits.append(f"{path.name}:{number}:{match.group(0)}")
check(not banned_hits, f"profiler docs: no changelog words ({banned_hits[:6]})")

link_problems = []
for path in [guide_path] + list(profiler_docs.rglob("*.md")) + [sdk_root / "samples" / "perf_profiler" / "README.md"] + sample_readmes:
    for target in re.findall(r"\]\(([^)]+)\)", path.read_text()):
        if target.startswith(("http:", "https:", "mailto:")):
            continue
        clean, _, section = target.partition("#")
        linked = (path.parent / clean).resolve() if clean else path
        if not linked.exists():
            link_problems.append(f"{path.relative_to(sdk_root)} -> {target}")
        elif section and linked == guide_path.resolve() and section not in guide_sections:
            link_problems.append(f"{path.relative_to(sdk_root)} -> {target}")
check(not link_problems, f"profiler docs: every relative link and guide section resolves ({link_problems[:6]})")

t13_problems = [text for text, bad in (("1 023rd", "1 023rd"), ("eight lessons", "eight lessons")) if bad in "".join(p.read_text() for p in profiler_docs.rglob("*.md"))]
check(not t13_problems, f"profiler docs: corrected numbers stay corrected ({t13_problems})")

# The pages for coding agents: every page in sdk/agents/ ships, is checked by check_agent_guide, is routed to from the core
# guide, and links only to files that exist; the core guide keeps the order of work and the report's reading order.
agent_pages = sorted((sdk_root / "agents").glob("*.md"))
core_guide = (sdk_root / "AGENTS.md").read_text()
sdk_make = (sdk_root.parent / "make" / "sdk.mk").read_text()
agent_problems = []
for path in agent_pages:
    if f"$(XODK_SDK)/agents/{path.name}" not in sdk_make:
        agent_problems.append(f"{path.name} is not in make/sdk.mk's XODK_SDK_AGENT_DOCS")
    if path.name != "findings.md" and f"sdk/agents/{path.name} $(XODK_SDK)" not in sdk_make:
        agent_problems.append(f"{path.name} is not checked by check_agent_guide")
    if f"agents/{path.name}" not in core_guide:
        agent_problems.append(f"{path.name} is not named in sdk/AGENTS.md")
for path in agent_pages + [sdk_root / "AGENTS.md", sdk_root / "README.md", sdk_root / "PERFORMANCE.md"]:
    for target in re.findall(r"\]\(([^)#\s]+)", path.read_text()):
        # THIRD_PARTY.md and docs/cpp_style.md come from the repository's root and docs/ when the SDK is staged.
        staged_from = {"THIRD_PARTY.md": sdk_root.parent / "THIRD_PARTY.md", "cpp_style.md": sdk_root.parent / "docs" / "cpp_style.md"}
        if target.startswith(("http:", "https:", "mailto:")) or (path.parent / target).exists():
            continue
        if not staged_from.get(pathlib.PurePosixPath(target).name, sdk_root / "missing").exists():
            agent_problems.append(f"{path.relative_to(sdk_root)} -> {target}")
check(not agent_problems, f"agent pages: each one ships, is checked, is routed to and links to files that exist ({agent_problems[:6]})")
check((sdk_root / "CLAUDE.md").read_text().strip() == "@AGENTS.md", "agent pages: sdk/CLAUDE.md imports AGENTS.md")
check(all(text in core_guide for text in ("the best picture first", "the person decides", "`captureQuality`", "`frames.measured`",
                                           "`typicalGpuMilliseconds`", "`sites[]`", "When something goes wrong")),
      "agent pages: the core guide keeps the order of work, the trade-offs, the report's reading order and the troubleshooting table")

# T7: per-frame values and the short report.
check(abs(report["spans"]["outer"]["msPerFrame"] - 6.0) < 1e-9 and abs(report["spans"]["outer"]["selfMsPerFrame"] - 3.0) < 1e-9
      and abs(report["waits"]["swap"]["msPerFrame"] - 2.0) < 1e-9
      and abs(report["gpu"]["passes"]["pass"]["msPerFrame"] - 3.0) < 1e-9,
      "profile report: every span, wait and pass total has its per-frame value")
short = xodk.profile_report_summary(budget_report)
check(len(short["findings"]) <= 5 and short["totalFindings"] >= len(short["findings"])
      and all("msPerFrame" in entry for entry in short["topSpans"])
      and all("msPerFrame" in entry for entry in short["topFunctions"]),
      f"profile summary: top five findings, spans and functions with per-frame values")


def simple_capture(duration_ms, span_ms, name="waves"):
    return {"format": "xodk-profile", "version": 1, "cyclesPerSecond": 1000 * million, "names": ["", name],
            "events": [[1, 0, 7, 1, 0, 1000 * million, 60000], [2, 0, 7, 6, 0, 1, 0],
                       [3, 0, 7, 2, 1, 0, 0], [4, span_ms * million, 7, 3, 1, 0, 0],
                       [5, duration_ms * million, 7, 6, 0, 2, 0]]}


# T8: compare verdict, noise band, --expect and --fail-on-regression.
before_file = pathlib.Path(tempfile.mkdtemp(prefix="xodk_compare_")) / "before.xprof"
after_file = before_file.parent / "after.xprof"
before_file.write_text(json.dumps(simple_capture(10, 8)))
after_file.write_text(json.dumps(simple_capture(5, 4)))
before_simple = xodk.profile_report_data(xodk.read_profile_capture(before_file))
after_simple = xodk.profile_report_data(xodk.read_profile_capture(after_file))
compare_rows = xodk.profile_compare_rows(before_simple, after_simple)
verdict = xodk.profile_compare_verdict(compare_rows)
check(verdict["improved"]["name"] == "average" or verdict["improved"]["name"] == "waves"
      and "improved" in verdict["summary"] and any(row["status"] == "improved" for row in compare_rows),
      f"profile compare: verdict names what improved ({verdict['summary']})")
expect_ok = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "compare", str(before_file), str(after_file),
                            "--expect", "span:waves<5ms", "--fail-on-regression", "--quiet", "--json"],
                           capture_output=True, text=True, timeout=60)
expect_bad = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "compare", str(before_file), str(after_file),
                             "--expect", "span:waves<2ms", "--quiet"], capture_output=True, text=True, timeout=60)
regress = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "compare", str(after_file), str(before_file),
                          "--fail-on-regression", "--quiet"], capture_output=True, text=True, timeout=60)
check(expect_ok.returncode == 0 and expect_bad.returncode == 1 and regress.returncode == 1
      and json.loads(expect_ok.stdout), f"profile compare: --expect and --fail-on-regression exit codes ({expect_ok.returncode}, {expect_bad.returncode}, {regress.returncode})")

# T9: check with no limits checks the budget; limits file; baseline regression.
check_dir = pathlib.Path(tempfile.mkdtemp(prefix="xodk_limits_"))
over_file = check_dir / "over.xprof"
over_file.write_text(json.dumps(budget_capture))
no_limits = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(over_file), "--budget-ms", "12"],
                           capture_output=True, text=True, timeout=60)
limits_file = check_dir / "profile_limits.json"
limits_file.write_text(json.dumps({"maxOverBudget": 0, "span": {"waves": 2.0}}))
with_limits = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(over_file), "--budget-ms", "12",
                              "--limits", str(limits_file)], capture_output=True, text=True, timeout=60)
baseline_file = check_dir / "baseline.xprof"
baseline_file.write_text(json.dumps(simple_capture(10, 8)))
regression_check = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(after_file),
                                   "--baseline", str(baseline_file), "--max-regression", "5"],
                                  capture_output=True, text=True, timeout=60)
check(no_limits.returncode == 1 and json.loads(no_limits.stdout)[0]["limit"] == "max-over-budget"
      and "check failed" in no_limits.stderr
      and with_limits.returncode == 1 and {"max-over-budget", "span"} <= {item["limit"] for item in json.loads(with_limits.stdout)}
      and regression_check.returncode == 0,
      f"profile check: default budget limit, limits file and baseline ({no_limits.returncode}, {with_limits.returncode}, {regression_check.returncode})")

# The shipped reference captures: each sample's planted finding first before the fix, with its source line, and gone after.
reference_expectations = {
    "cpu_hot_function": ("hot_line", "main.cpp:99"),
    "draw_calls": ("immediate_mode_draws", "main.cpp:189"),
    "gpu_overdraw": ("overdraw", "main.cpp:134"),
    "audio_thread": ("software_mixing_cost", "main.cpp:98"),
    "file_stalls": ("file_io_in_frame", "main.cpp:69"),
    "memory": ("leak", "main.cpp:50"),
    "cache_misses": ("cache_misses", "main.cpp:103"),
    "nv2a_pipeline": ("nv2a_heavy_vertex_load", "main.cpp:288"),
}
reference_problems = []
for sample, (expected_id, expected_line) in reference_expectations.items():
    for side in ("before", "after"):
        capture_path = sdk_root / "samples" / "perf_profiler" / sample / "captures" / f"{side}.xprof"
        if not capture_path.is_file():
            reference_problems.append(f"{sample}/{side}: missing")
            continue
        sample_report = xodk.profile_report_data(xodk.read_profile_capture(capture_path))
        performance = [finding for finding in sample_report["findings"] if finding.get("category") != "capture"]
        first = performance[0] if performance else None
        if side == "before":
            if first is None or first["id"] != expected_id or not any(expected_line in place for place in first.get("where", [])):
                reference_problems.append(f"{sample}/before: {first and first['id']} {first and first.get('where')} != {expected_id} {expected_line}")
        else:
            if any(finding["id"] == expected_id and any(expected_line in place for place in finding.get("where", [])) for finding in performance):
                reference_problems.append(f"{sample}/after: {expected_id} at {expected_line} remains")
            if sample == "nv2a_pipeline" and any(finding["category"] == "nv2a" for finding in performance):
                reference_problems.append(f"{sample}/after: an NV2A finding remains")
check(not reference_problems, f"reference captures: planted finding and line come first, and are gone after the fix ({reference_problems[:4]})")

# A title that holds its frame budget can still leak or break up its sound: the next step names that finding, and a
# fixed capture's says there is nothing to do.
def sample_capture(sample, side):
    return sdk_root / "samples" / "perf_profiler" / sample / "captures" / f"{side}.xprof"


next_steps = {(sample, side): xodk.profile_report_data(xodk.read_profile_capture(sample_capture(sample, side)))["verdict"]
              for sample in ("memory", "audio_thread") for side in ("before", "after")}
check(all(verdict["status"] == "within_budget" for verdict in next_steps.values())
      and next_steps[("memory", "before")]["next"].startswith("fix 1 (leak)")
      and next_steps[("audio_thread", "before")]["next"].startswith("fix 1 (software_mixing_cost)")
      and next_steps[("memory", "after")]["next"].startswith("no action needed")
      and next_steps[("audio_thread", "after")]["next"].startswith("no action needed"),
      f"profile report: a leak or broken audio on a frame within budget is the next step ({[v['next'][:28] for v in next_steps.values()]})")

# --fail-on-regression and check --baseline judge the same key rows. A GPU pass that only one capture has (the fix
# removed or renamed it) is not judged, and every shipped fix passes both against its own before capture.
one_sided = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "compare", str(sample_capture("cpu_hot_function", "before")),
                            str(sample_capture("gpu_overdraw", "after")), "--fail-on-regression", "--quiet", "--json"],
                           capture_output=True, text=True, timeout=120)
one_sided_rows = json.loads(one_sided.stdout) if one_sided.stdout.startswith("[") else []
check("Traceback" not in one_sided.stderr and any(row["section"] == "GPU passes" and (row["a"] is None) != (row["b"] is None)
                                                  for row in one_sided_rows),
      f"profile compare: --fail-on-regression with a GPU pass in one capture only ({one_sided.returncode}, {one_sided.stderr[-80:]!r})")
baseline_problems = []
for sample in reference_expectations:
    fixed = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(sample_capture(sample, "after")),
                            "--baseline", str(sample_capture(sample, "before"))], capture_output=True, text=True, timeout=120)
    broken = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "compare", str(sample_capture(sample, "after")),
                             str(sample_capture(sample, "before")), "--fail-on-regression", "--quiet"],
                            capture_output=True, text=True, timeout=120)
    if fixed.returncode != 0:
        baseline_problems.append(f"{sample}: the fix fails its baseline ({fixed.stdout[:120]})")
    if "Traceback" in broken.stderr:
        baseline_problems.append(f"{sample}: compare raised")
check(not baseline_problems, f"profile check: every shipped fix passes --baseline against its before capture ({baseline_problems[:3]})")
slower = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(sample_capture("cpu_hot_function", "before")),
                         "--baseline", str(sample_capture("cpu_hot_function", "after")), "--max-over-budget", "100000"],
                        capture_output=True, text=True, timeout=120)
check(slower.returncode == 1 and any(item["limit"] == "max-regression" and item["name"] == "average" for item in json.loads(slower.stdout)),
      f"profile check: a slower frame average fails --baseline ({slower.returncode})")

# The limits file: an unknown key is an error that names the keys, so a mistyped limit never passes unseen.
unknown_limits = check_dir / "unknown_limits.json"
unknown_limits.write_text(json.dumps({"max-frame-ms": 5, "maxFrameMs": 5}))
unknown_check = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(sample_capture("gpu_overdraw", "after")),
                                "--limits", str(unknown_limits)], capture_output=True, text=True, timeout=60)
known_limits = check_dir / "known_limits.json"
known_limits.write_text(json.dumps({key: {"budgetMs": 16.7, "maxFrameMs": 5, "p99Ms": 5, "maxOverBudget": 0, "span": {},
                                          "counter": {}, "baseline": str(sample_capture("gpu_overdraw", "before")),
                                          "maxRegressionPercent": 5}[key] for key in xodk.PROFILE_LIMITS_KEYS}))
known_check = subprocess.run([sys.executable, "-I", str(TOOL), "profile", "check", str(sample_capture("gpu_overdraw", "after")),
                              "--limits", str(known_limits)], capture_output=True, text=True, timeout=60)
limits_page = (profiler_docs / "reference" / "capture_options.md").read_text()
unknown_message = unknown_check.stdout + unknown_check.stderr
check(unknown_check.returncode != 0 and "unknown key max-frame-ms" in unknown_message and "maxFrameMs, p99Ms" in unknown_message
      and known_check.returncode == 1 and {"max-frame-ms", "p99-ms"} == {item["limit"] for item in json.loads(known_check.stdout)}
      and all(f"| `{key}` |" in limits_page for key in xodk.PROFILE_LIMITS_KEYS),
      f"profile check: the limits file's keys are documented and an unknown key is refused ({unknown_check.returncode}, {known_check.returncode})")

# The frame measured draw by draw is paced by the profiler: it is listed, and left out of the frame statistics and the
# verdict. The NV2A sample's fixed capture has one such frame of 27.5 ms and no other frame over budget.
nv2a_captures = sdk_root / "samples" / "perf_profiler" / "nv2a_pipeline" / "captures"
nv2a_after = xodk.profile_report_data(xodk.read_profile_capture(nv2a_captures / "after.xprof"))
after_frames = nv2a_after["frames"]
check(nv2a_after["verdict"]["status"] == "within_budget" and after_frames["overBudget"] == 0
      and len(after_frames["measured"]) == 1 and after_frames["measured"][0]["milliseconds"] > after_frames["budgetMs"] * 1.03
      and after_frames["counted"] == after_frames["count"] - 1
      and after_frames["longestMilliseconds"] <= after_frames["budgetMs"] * 1.03
      and all(frame["frame"] != after_frames["measured"][0]["frame"] for frame in after_frames["slowest"])
      and "Not counted: 1 frame" in nv2a_after["verdict"]["summary"]
      and not any(finding["id"] in ("hitches", "over_budget") for finding in nv2a_after["findings"]),
      f"profile report: the frame measured draw by draw is not counted against the budget ({nv2a_after['verdict']['summary']})")
# A finding's cost is the draws' time on a typical frame: no draw costs more than its GPU pass takes on the other frames.
after_costly = [finding for finding in nv2a_after["findings"] if finding["id"] == "costly_draw_few_pixels"]
after_terrain = nv2a_after["gpu"]["passes"]["terrain"]["averageMilliseconds"]
check(len(after_costly) == 1 and after_costly[0]["costMsPerFrame"] <= after_terrain
      and nv2a_after["capturedFrame"]["typicalGpuMilliseconds"] < nv2a_after["capturedFrame"]["gpuMilliseconds"]
      and "in the frame measured draw by draw" in after_costly[0]["summary"],
      f"profile report: a measured draw's cost is its typical time ({after_costly and after_costly[0]['summary']})")
# An NV2A finding names its call sites costliest first. A per-pixel finding lists a vertex-bound draw's call site
# without counting its GPU time, so the terrain's vertex load ranks ahead of the floor's combiner and filter findings.
nv2a_before = xodk.profile_report_data(xodk.read_profile_capture(nv2a_captures / "before.xprof"))
before_nv2a = {finding["id"]: finding for finding in nv2a_before["findings"] if finding["category"] == "nv2a"}
dead_stage = before_nv2a.get("nv2a_dead_combiner_stage", {})
vertex_load = before_nv2a.get("nv2a_heavy_vertex_load", {})
dead_sites = dead_stage.get("sites") or []
check(len(dead_sites) == 2 and "main.cpp:264" in dead_sites[0]["site"] and dead_sites[0]["costMs"] > 0
      and "main.cpp:288" in dead_sites[1]["site"] and dead_sites[1]["costMs"] == 0 and "vertex work" in dead_sites[1].get("note", "")
      and "main.cpp:264" in dead_stage["where"][0] and "main.cpp:288" in dead_stage["where"][1]
      and "main.cpp:288" in vertex_load["where"][0]
      and vertex_load["costMsPerFrame"] > 10 * dead_stage["costMsPerFrame"]
      and vertex_load["costMsPerFrame"] <= nv2a_before["frames"]["averageMilliseconds"],
      f"profile report: NV2A findings name every call site, costliest first ({dead_sites}, {vertex_load.get('costMsPerFrame')})")
typical_draws = [{"span": "terrain", "frame": 2, "gpuNanoseconds": 20e6}, {"span": "terrain", "frame": 2, "gpuNanoseconds": 5e6},
                 {"span": "floor", "frame": 2, "gpuNanoseconds": 1e6}, {"span": "sky", "frame": 2, "gpuNanoseconds": 3e6}]
xodk.profile_typical_draw_times(typical_draws, {"terrain": {"values": [5.0, 5.0, 25.0, 5.0, 5.0]},
                                                "floor": {"values": [1.0, 1.0, 1.0, 1.0]}, "sky": {"values": [1.0, 1.0]}})
check([round(draw.get("typicalGpuNanoseconds", 0) / 1e6, 3) for draw in typical_draws] == [4.0, 1.0, 0, 0]
      and [xodk.profile_draw_cost_ms(draw) for draw in typical_draws[2:]] == [1.0, 3.0],
      f"profile report: draws are scaled to their pass's median only when it is well below the measured frame ({typical_draws})")

# Starting a recording: the title answers the request at its next frame. A title with too little free memory answers but
# does not record (its ring still holds its last recording): a draws capture's 16 MB ring falls back to 8 MB, 4 MB and the
# title's default, and the size is written every time so an earlier capture's size is not used again. A title that
# records nothing at any size fails the capture rather than letting it save the old events.
class FakeTitle:
    def __init__(self, room):
        self.room, self.asked, self.state = room, [], {"recording": 0, "request": 0}

    def request(self, host, port, features, mem, address, word, values=()):
        fields = dict(values)
        self.asked.append(fields.get(xodk.PROFILE_REQUESTED_BYTES_OFFSET))
        size = fields.get(xodk.PROFILE_REQUESTED_BYTES_OFFSET) or 2 * 1024 * 1024
        self.state = {"recording": 1 if size <= self.room else 0, "request": 0}

    def read(self, host, port, mem, address):
        return dict(self.state)


saved_functions = (xodk.profile_request, xodk.profile_read_state, xodk.say, xodk.fail)
said = []
try:
    xodk.say = said.append
    def fake_fail(message):
        raise RuntimeError(message)
    xodk.fail = fake_fail
    short = FakeTitle(5 * 1024 * 1024)
    xodk.profile_request, xodk.profile_read_state = short.request, short.read
    ring = xodk.profile_start_recording("h", 1, None, object(), 0, [(xodk.PROFILE_REQUESTED_OPTIONS_OFFSET, 1)], 16 * 1024 * 1024, shrink=True)
    check(ring == 4 * 1024 * 1024 and short.asked == [16 * 1024 * 1024, 8 * 1024 * 1024, 4 * 1024 * 1024]
          and any("16 MB" in line for line in said),
          f"profile capture: a title with no room for a 16 MB ring records with a smaller one ({ring}, {short.asked}, {said})")
    plain = FakeTitle(64 * 1024 * 1024)
    xodk.profile_request, xodk.profile_read_state = plain.request, plain.read
    ring = xodk.profile_start_recording("h", 1, None, object(), 0, [(xodk.PROFILE_REQUESTED_OPTIONS_OFFSET, 0)])
    check(ring == 0 and plain.asked == [0], f"profile capture: a capture without a ring size asks for the title's default ({plain.asked})")
    full = FakeTitle(0)
    xodk.profile_request, xodk.profile_read_state = full.request, full.read
    try:
        xodk.profile_start_recording("h", 1, None, object(), 0, [], 16 * 1024 * 1024, shrink=True)
        message = ""
    except RuntimeError as error:
        message = str(error)
    check("could not start recording" in message and full.asked == [16 * 1024 * 1024, 8 * 1024 * 1024, 4 * 1024 * 1024, 0],
          f"profile capture: a title with no room for any ring fails the capture ({message!r}, {full.asked})")
    silent = FakeTitle(0)
    silent.request = lambda *arguments, **keywords: silent.state.update(request=1)
    xodk.profile_request, xodk.profile_read_state = silent.request, silent.read
    ring = xodk.profile_start_recording("h", 1, None, object(), 0, [], 0, wait=0.1)
    check(ring is None, f"profile capture: a title that answers no request is reported as not answering ({ring})")
finally:
    xodk.profile_request, xodk.profile_read_state, xodk.say, xodk.fail = saved_functions

# A capture whose events are from another recording than its CPU samples and switches (the samples start 1.2 s after
# the last event) is flagged first and lowers trust; one whose samples fall inside the events is not.
apart_capture = json.loads(json.dumps(capture))
apart_capture["cpuSamples"]["samples"] = [[1213 * million, 7, 0], [1214 * million, 7, 0]]
apart_capture["switches"] = [[1215 * million, 7, 9, 0, 0, 0, 0]]
apart_report = xodk.profile_report_data(apart_capture)
apart_ids = [finding["id"] for finding in apart_report["findings"]]
check(apart_ids[:1] == ["events_out_of_time"] and abs(xodk.profile_events_apart_ms(apart_capture) - 1200) < 1e-6
      and "events_out_of_time" not in [finding["id"] for finding in report["findings"]]
      and xodk.profile_events_apart_ms(capture) == 0,
      f"profile report: events from another recording than the samples are flagged ({apart_ids[:3]})")

# A deploy to a named console takes only that console's launcher: its debugger's address, or the debugger's MAC address
# with bit 0 of the last byte clear. With two consoles on, the other one's launcher is never taken.
saved_neighbour, saved_status, saved_fail = xodk.neighbour_mac, xodk.quiet_status, xodk.fail
own_server, other_server = ("192.0.2.10", "00:50:F2:00:00:10"), ("192.0.2.20", "00:50:f2:00:00:20")
try:
    xodk.neighbour_mac = lambda address: "00:50:f2:00:00:11" if address == "192.0.2.11" else None
    xodk.quiet_status = lambda host, port: None
    check(xodk.servers_on_console([other_server, own_server], "192.0.2.11") == [own_server]
          and xodk.servers_on_console([other_server], "192.0.2.11") == []
          and xodk.servers_on_console([other_server], None) == [other_server]
          and xodk.servers_on_console([other_server], "127.0.0.1") == [other_server],
          "deploy: only the named console's launcher is taken")
    xodk.neighbour_mac = lambda address: None
    xodk.quiet_status = lambda host, port: {"mac": "00:50:F2:00:00:11"}
    check(xodk.servers_on_console([other_server, own_server], "192.0.2.11") == [own_server],
          "deploy: the debugger's own answer gives its MAC address when the ARP table has none")

    def refuse(message):
        raise RuntimeError(message)
    xodk.fail = refuse
    try:
        picked = xodk.pick_ftp_server([other_server], "192.0.2.11")
    except RuntimeError as error:
        picked = str(error)
    check("other consoles" in picked, f"deploy: another console's launcher alone is refused ({picked!r})")
finally:
    xodk.neighbour_mac, xodk.quiet_status, xodk.fail = saved_neighbour, saved_status, saved_fail

# xemu's emulated card gets an even MAC address (a title sharing the card with the debugger uses the card's with bit 0
# clear, and only the first DHCP client's address has the forwarded ports), under a valid factory checksum.
with tempfile.TemporaryDirectory() as eeprom_folder:
    eeprom_folder = pathlib.Path(eeprom_folder)
    image = bytearray(range(256))
    image[xodk.EEPROM_MAC_ADDRESS:xodk.EEPROM_MAC_ADDRESS + 6] = bytes.fromhex("0050f231fda9")
    xodk.write_eeprom_checksum(image, xodk.EEPROM_FACTORY_SECTION)
    (eeprom_folder / "eeprom.bin").write_bytes(image)
    changed = xodk.give_card_even_mac_address(eeprom_folder)
    written = bytearray((eeprom_folder / "eeprom.bin").read_bytes())
    stored = written[xodk.EEPROM_FACTORY_SECTION[0]:xodk.EEPROM_FACTORY_SECTION[0] + 4]
    expected = bytearray(written)
    xodk.write_eeprom_checksum(expected, xodk.EEPROM_FACTORY_SECTION)
    outside = written[:0x30] + written[0x60:] == image[:0x30] + image[0x60:]
    check(changed and written[xodk.EEPROM_MAC_ADDRESS:xodk.EEPROM_MAC_ADDRESS + 6].hex() == "0050f231fda8" and expected == written
          and stored != image[0x30:0x34] and outside,
          f"xemu: an odd card MAC address is made even under a new factory checksum ({written[0x40:0x46].hex()})")
    check(not xodk.give_card_even_mac_address(eeprom_folder) and (eeprom_folder / "eeprom.bin").read_bytes() == bytes(written),
          "xemu: an even card MAC address is left as it is")

# A new EEPROM comes from an xemu started for it (a script stands in for xemu: it notes its PID and SDL's video driver,
# writes the 256 bytes and waits to be stopped). Started with -qmp, as `xemu start` does, it serves QMP there instead:
# its greeting, an empty answer to each command, and its exit at quit.
STAND_IN_XEMU = """import json, os, pathlib, re, socket, sys, time
config = pathlib.Path(sys.argv[sys.argv.index("-config_path") + 1]).read_text(encoding="utf-8")
eeprom = pathlib.Path(re.search(r"eeprom_path = '(.*)'", config).group(1))
eeprom.with_name("started").write_text(f"{os.getpid()} {os.environ.get('SDL_VIDEODRIVER', 'none')}")
if "exits" in pathlib.Path(sys.argv[0]).name:
    sys.exit(1)
if "-qmp" not in sys.argv:
    eeprom.write_bytes(bytes(256))
    time.sleep(60)
    sys.exit(0)
kind, _, address = sys.argv[sys.argv.index("-qmp") + 1].removesuffix(",server,nowait").partition(":")
if kind == "unix":
    server = socket.socket(socket.AF_UNIX)
    server.bind(address)
else:
    server = socket.socket(socket.AF_INET)
    server.bind((address.rpartition(":")[0], int(address.rpartition(":")[2])))
server.listen(4)
asked = eeprom.with_name("asked")
while True:
    connection, _ = server.accept()
    stream = connection.makefile("rw")
    stream.write(json.dumps({"QMP": {"version": {}, "capabilities": []}}) + "\\n")
    stream.flush()
    for line in stream:
        request = json.loads(line)
        with open(asked, "a") as record:
            record.write(json.dumps(request) + "\\n")
        if request["execute"] == "human-monitor-command":
            stream.write(json.dumps({"event": "STAND_IN", "data": {}}) + "\\n")
        stream.write(json.dumps({"return": "" if request["execute"] == "human-monitor-command" else {}}) + "\\n")
        stream.flush()
        if request["execute"] == "quit":
            sys.exit(0)
    connection.close()
"""
if True:
    with tempfile.TemporaryDirectory() as eeprom_folder:
        eeprom_folder = pathlib.Path(eeprom_folder)
        stand_in = stand_in_program(eeprom_folder, "xemu", STAND_IN_XEMU)
        exiting = stand_in_program(eeprom_folder, "xemu_exits", STAND_IN_XEMU)
        saved_driver = os.environ.pop("SDL_VIDEODRIVER", None)
        saved_fail = xodk.fail

        def refuse(message):
            raise RuntimeError(message)
        xodk.fail = refuse
        try:
            written_folder = eeprom_folder / "written"
            written_folder.mkdir()
            xodk.make_eeprom(str(stand_in), written_folder)
            written = bytearray((written_folder / "eeprom.bin").read_bytes())
            expected = bytearray(written)
            xodk.write_eeprom_checksum(expected, xodk.EEPROM_USER_SECTION)
            hd_modes = xodk.VIDEO_480P | xodk.VIDEO_720P | xodk.VIDEO_1080I
            pid, driver = (written_folder / "started").read_text().split()
            check(struct.unpack_from("<I", written, xodk.EEPROM_VIDEO_FLAGS)[0] == hd_modes and expected == written,
                  "xemu: a new EEPROM gets the HD modes under a valid user checksum")
            check(not xodk.process_runs(int(pid)) and not (written_folder / "run" / "eeprom.toml").exists(),
                  "xemu: the xemu that wrote the EEPROM is stopped and its settings file removed")
            # SDL's offscreen driver has OpenGL on Linux only: elsewhere xemu starts with its window.
            check(driver == ("offscreen" if sys.platform.startswith("linux") else "none"),
                  f"xemu: the EEPROM's xemu runs offscreen on Linux and with its window elsewhere ({sys.platform}: {driver})")
            saved_wayland = os.environ.pop("WAYLAND_DISPLAY", None)
            try:
                offscreen = xodk.xemu_environment(False, "linux")
                asked = xodk.xemu_environment(True, "linux")
                os.environ["WAYLAND_DISPLAY"] = "wayland-0"
                wayland = xodk.xemu_environment(True, "linux")
                unasked = xodk.xemu_environment(False, "darwin")
            finally:
                os.environ.pop("WAYLAND_DISPLAY", None)
                if saved_wayland is not None:
                    os.environ["WAYLAND_DISPLAY"] = saved_wayland
            check(offscreen[0].get("SDL_VIDEODRIVER") == "offscreen" and not offscreen[1]
                  and "SDL_VIDEODRIVER" not in asked[0] and asked[1] and wayland[0].get("SDL_VIDEODRIVER") == "x11" and wayland[1],
                  "xemu: on Linux an xemu without a window takes SDL's offscreen driver, and one with a window X11 under Wayland")
            check("SDL_VIDEODRIVER" not in unasked[0] and unasked[1],
                  "xemu: on macOS an xemu started without a window shows it, as SDL's offscreen driver has no OpenGL there")
            # An xemu that exits before it writes the file (macOS's, on the offscreen driver): the report names the
            # missing file, not the signal that found no process.
            missing_folder = eeprom_folder / "missing"
            missing_folder.mkdir()
            try:
                xodk.make_eeprom(str(exiting), missing_folder, seconds=1)
                outcome = "no error"
            except Exception as error:
                outcome = f"{type(error).__name__}: {error}"
            check(outcome.startswith("RuntimeError: xemu did not write") and not (missing_folder / "run" / "eeprom.toml").exists(),
                  f"xemu: an xemu that exits without writing the EEPROM is reported as that ({outcome})")
            # A folder whose setup stopped part-way has a BIOS and a disk but no debugger: it is not started as a console.
            unfinished = eeprom_folder / "unfinished"
            unfinished.mkdir()
            for name in ("bios.bin", "hdd.qcow2", xodk.SETUP_UNFINISHED):
                (unfinished / name).write_bytes(b"")
            try:
                xodk.xemu_start(argparse.Namespace(xemu=str(stand_in), folder=str(unfinished)))
                outcome = "no error"
            except Exception as error:
                outcome = f"{type(error).__name__}: {error}"
            check(outcome.startswith("RuntimeError: `xodk xemu setup` did not finish") and not (unfinished / "run" / "xemu.pid").exists(),
                  f"xemu: a folder whose setup did not finish is not started ({outcome})")
            reaped = subprocess.Popen([sys.executable, "-c", "pass"], **xodk.detached())
            reaped.wait(30)
            try:
                xodk.end_process_group(reaped)
                outcome = "no error"
            except Exception as error:
                outcome = f"{type(error).__name__}: {error}"
            check(outcome == "no error", f"xemu: ending a process group that is already gone is not an error ({outcome})")

            # xemu start and stop against the stand-in: the instance's files, QMP's forwards, and a stop that leaves
            # nothing running. On Windows QMP is a TCP port of this PC kept in run/qmp.port, the stop asks xemu to quit
            # through it, and the PID the tool holds is cmd.exe's (the stand-in's launcher), named xemu for it here.
            started_folder = (eeprom_folder / "started instance").resolve()
            started_folder.mkdir()
            for name in ("bios.bin", "hdd.qcow2"):
                (started_folder / name).write_bytes(b"")
            saved_command, saved_say = xodk.process_command, xodk.say
            said = []
            xodk.say = said.append
            if sys.platform == "win32":
                xodk.process_command = lambda pid: "C:\\stand-in\\xemu.exe"
            start = argparse.Namespace(xemu=str(stand_in), folder=str(started_folder), ftp_port=0, gdb_port=0, http_port=0,
                                       launcher_discovery_port=0, debugger_discovery_port=0, emulator_gdb=None, iso=None, window=False,
                                       lock=str(eeprom_folder / "xemu.lock"), xemu_argument=[], ftp_passive_ports="none", json=True)
            printed, saved_stdout = io.StringIO(), sys.stdout
            sys.stdout = printed
            try:
                xodk.xemu_start(start)
                outcome = "no error"
            except Exception as error:
                outcome = f"{type(error).__name__}: {error}"
            finally:
                sys.stdout = saved_stdout
            run = started_folder / "run"
            status = json.loads((run / "status.json").read_text()) if (run / "status.json").exists() else {}
            pid = xodk.running_pid(run / "xemu.pid")
            asked = [json.loads(line) for line in (started_folder / "asked").read_text().splitlines()] if (started_folder / "asked").exists() else []
            forwards = [request["arguments"]["command-line"] for request in asked if request["execute"] == "human-monitor-command"]
            check(outcome == "no error" and pid is not None and status.get("pid") == pid
                  and status.get("xodk.consoleAddress") == f"localhost:{start.gdb_port}" and json.loads(printed.getvalue()) == status,
                  f"xemu start: the stand-in runs and the folder's status names it and its addresses ({outcome}, {status})")
            check(len(forwards) == 3 and forwards[0] == f"hostfwd_add xemu-netdev tcp::{start.gdb_port}-10.0.2.100:2159"
                  and all(forward.startswith("hostfwd_add xemu-netdev udp::") for forward in forwards[1:]),
                  f"xemu start: the debugger's port and the two discovery ports are forwarded through QMP ({forwards})")
            argument, address = xodk.qmp_endpoint(run)
            check((isinstance(address, tuple) and argument == f"tcp:127.0.0.1:{address[1]},server,nowait" and (run / "qmp.port").exists())
                  if sys.platform == "win32" else (address == str(run / "qmp.sock") and argument == f"unix:{address},server,nowait"),
                  f"xemu start: QMP is a unix socket in run/, on Windows a TCP port of this PC kept in run/qmp.port ({argument})")
            config = (run / "xemu.toml").read_text(encoding="utf-8")
            check(f"hdd_path = '{started_folder / 'hdd.qcow2'}'" in config and (started_folder / "eeprom.bin").stat().st_size == 256,
                  "xemu start: the settings file names the folder's disk as it is, and the folder got its EEPROM")
            # While it runs, a second xemu's --lock waits: the file is free again once this one has stopped.
            try:
                xodk.take_xemu_lock(start.lock, seconds=0).close()
                held = "free"
            except RuntimeError as error:
                held = str(error)
            check("stayed taken" in held, f"xemu start: --lock's file is taken while the xemu runs ({held})")
            stand_in_pid = int((started_folder / "started").read_text().split()[0])
            xodk.xemu_stop(argparse.Namespace(folder=str(started_folder)))
            deadline = time.monotonic() + 10
            while xodk.process_runs(stand_in_pid) and time.monotonic() < deadline:
                if hasattr(os, "waitpid") and sys.platform != "win32":
                    try:
                        os.waitpid(stand_in_pid, os.WNOHANG)  # started from this process here, so it is this one's to reap
                    except ChildProcessError:
                        pass
                time.sleep(0.1)
            check(not xodk.process_runs(stand_in_pid) and xodk.running_pid(run / "xemu.pid") is None
                  and not (run / "status.json").exists() and not (run / "xemu.pid").exists() and not (run / "qmp.port").exists(),
                  f"xemu stop: the stand-in is gone, with the folder's PID, status and QMP port files ({said[-1:]})")
            if sys.platform == "win32":
                check(asked and (started_folder / "asked").read_text().splitlines()[-1] == json.dumps({"execute": "quit"}),
                      "xemu stop: on Windows xemu is asked to quit through QMP, so that it closes its disk image")
            try:
                xodk.take_xemu_lock(start.lock, seconds=0).close()
                held = "free"
            except RuntimeError as error:
                held = str(error)
            check(held == "free", f"xemu stop: --lock's file is free again ({held})")
            xodk.xemu_stop(argparse.Namespace(folder=str(started_folder)))
            check(said[-1] == "no xemu of this folder runs", f"xemu stop: a folder whose xemu does not run says so ({said[-1]!r})")
            xodk.process_command, xodk.say = saved_command, saved_say
        finally:
            xodk.fail = saved_fail
            if saved_driver is not None:
                os.environ["SDL_VIDEODRIVER"] = saved_driver

# What the tool asks the system about processes and files, each system its own way.
check(xodk.process_runs(os.getpid()) and (xodk.process_command(os.getpid()) or "").lower().find("python") >= 0,
      f"processes: this one runs, and is named as a Python ({xodk.process_command(os.getpid())!r})")
ended = subprocess.Popen([sys.executable, "-c", "pass"])
ended.wait(30)
check(not xodk.process_is(ended.pid, "python") and not xodk.process_is(os.getpid(), "xemu"),
      "processes: one that ended is not the program a PID file names, and neither is another program with its number")
check(xodk.process_is(os.getpid(), "pad-relay" if sys.platform == "win32" else "main.py"),
      "processes: a running one is told by its command line, on Windows (which gives only the program) by being a Python")
with tempfile.TemporaryDirectory() as lock_folder:
    first, second = open(pathlib.Path(lock_folder) / "start.lock", "a"), open(pathlib.Path(lock_folder) / "start.lock", "a")
    taken, refused = xodk.try_lock(first), not xodk.try_lock(second)
    first.close()
    freed = xodk.try_lock(second)
    second.close()
    check(taken and refused and freed, f"locks: a file's lock is held by one opener at a time and freed when it closes ({taken}, {refused}, {freed})")
arp = ("\r\nInterface: 192.168.1.20 --- 0x7\r\n  Internet Address      Physical Address      Type\r\n"
       "  192.168.1.5           00-50-f2-12-ab-cd     dynamic   \r\n  192.168.1.50          00-50-F2-77-32-F1     dynamic   \r\n"
       "  192.168.1.255         ff-ff-ff-ff-ff-ff     static    \r\n")
check(xodk.windows_arp_mac(arp, "192.168.1.50") == "00:50:f2:77:32:f1" and xodk.windows_arp_mac(arp, "192.168.1.5") == "00:50:f2:12:ab:cd"
      and xodk.windows_arp_mac(arp, "192.168.1.51") is None and xodk.windows_arp_mac("No ARP Entries Found.\r\n", "192.168.1.50") is None,
      "deploy: Windows's ARP listing gives a console's MAC address as the consoles write theirs")
check(xodk.tcp_host("localhost") == "127.0.0.1" and xodk.tcp_host("192.168.1.50") == "192.168.1.50" and xodk.tcp_host("oxos-gdb.local") == "oxos-gdb.local",
      "connections: localhost is reached at 127.0.0.1, where xemu's forwards and the serial bridge listen")

# The serial bridge's COM port on Windows: no serial port here, so only what it says of a device that is none.
if sys.platform == "win32":
    import ctypes
    saved_fail = xodk.fail

    def refuse(message):
        raise RuntimeError(message)
    xodk.fail = refuse
    outcomes = {}
    try:
        for device in ("COM254", "NUL"):
            try:
                xodk.open_serial(device, 115200)
                outcomes[device] = "opened"
            except RuntimeError as error:
                outcomes[device] = str(error)
    finally:
        xodk.fail = saved_fail
    check(ctypes.sizeof(xodk.WindowsSerialPort.DCB) == 28 and outcomes["COM254"].startswith("COM254: ") and "not a serial port" in outcomes["NUL"],
          f"serial bridge: a COM port that is not there and a device that is no serial port are reported as that ({outcomes})")

# A pad server's socket: a unix socket, or on Windows a TCP port of this PC that the socket's file names.
with tempfile.TemporaryDirectory() as pad_folder:
    pad_path = pathlib.Path(pad_folder) / xodk.PAD_SOCKET
    listener = xodk.pad_listener(pad_path)
    endpoint = xodk.pad_endpoint(pad_path)
    client = xodk.connect_pad(pad_path, 5)
    served, _ = listener.accept()
    client.sendall(b"state\n")
    received = served.recv(16)
    for each in (client, served, listener):
        each.close()
    check(received == b"state\n" and (re.fullmatch(r"127\.0\.0\.1:\d+", endpoint) if sys.platform == "win32" else endpoint == str(pad_path)),
          f"pad: a client reaches the server through the socket's path, on Windows through the port its file names ({endpoint})")
    pad_path.unlink(missing_ok=True)
    try:
        xodk.connect_pad(pad_path, 1).close()
        outcome = "connected"
    except OSError:
        outcome = "refused"
    check(outcome == "refused", "pad: without a server the connection is refused as an OSError")

# The virtual pad reaches its own xemu alone: xemu.toml and the environment of each kind of xemu the tool starts.
with tempfile.TemporaryDirectory() as config_folder:
    config_folder = pathlib.Path(config_folder)
    guid = xodk.sdl_joystick_guid(xodk.pad_name(config_folder))
    other_guid = xodk.sdl_joystick_guid(xodk.pad_name(config_folder / "other"))
    texts = {}
    for name, pad_guid, no_pads in (("pad", guid, False), ("offscreen", None, True), ("window", None, False)):
        xodk.write_xemu_config(config_folder / f"{name}.toml", config_folder, None, 2121, 8080, range(0), pad_guid, no_pads=no_pads)
        texts[name] = (config_folder / f"{name}.toml").read_text(encoding="utf-8")
    check(guid != other_guid and guid[8:12] == "0912" and guid[16:20] == "0100" and guid[8:12] != "5e04",
          f"pad: each folder's pad has a GUID of its own under the virtual pad's identity, not an Xbox 360 pad's ({guid})")
    check("auto_bind = false" in texts["pad"] and f"port1 = '{guid}'" in texts["pad"] and "port2 = ''" in texts["pad"]
          and not xodk.binds_new_pads(texts["pad"]),
          "xemu: with the virtual pad, xemu.toml binds port 1 to the folder's pad alone and binds no controller found later")
    check("auto_bind = false" in texts["offscreen"] and "port1 = ''" in texts["offscreen"] and not xodk.binds_new_pads(texts["offscreen"]),
          "xemu: offscreen without the virtual pad, xemu.toml binds no controller")
    check("[input" not in texts["window"] and xodk.binds_new_pads(texts["window"]),
          "xemu: with a window and without the virtual pad, xemu.toml leaves the controllers to xemu, which binds the real ones")
check(xodk.binds_new_pads(None) and xodk.binds_new_pads("[input]\nauto_bind = true\n") and xodk.binds_new_pads("[general]\nauto_bind = false\n")
      and not xodk.binds_new_pads("[general]\nx = 1\n\n[input]\nauto_bind  =  false  # the tool's\n\n[input.bindings]\nport1 = ''\n"),
      "xemu: only auto_bind = false in the [input] table stops xemu binding new controllers; xemu's own settings count as binding")
entry = xodk.PAD_IGNORE_ENTRY
without_pad = xodk.xemu_pad_environment({"HOME": "/home/user"}, False)
with_pad = xodk.xemu_pad_environment({"HOME": "/home/user"}, True)
check(entry == "0x1209/0x0001" and without_pad == {"HOME": "/home/user", xodk.SDL_IGNORE_DEVICES: entry} and xodk.ignores_virtual_pads(without_pad),
      "xemu: an xemu without the virtual pad is started with SDL ignoring the tool's virtual pads, by their vendor and product")
check(xodk.SDL_IGNORE_DEVICES not in with_pad and not xodk.ignores_virtual_pads(with_pad)
      and with_pad[xodk.SDL_MAPPINGS].startswith("03000000091200000100000010010000,XODK virtual pad,a:b0,b:b1,")
      and "leftshoulder:b4" in with_pad[xodk.SDL_MAPPINGS] and with_pad[xodk.SDL_MAPPINGS].endswith("platform:Linux,"),
      "xemu: an xemu with the virtual pad does not ignore it and gets its mapping, an Xbox 360 pad's under the pad's identity")
kept = xodk.xemu_pad_environment({xodk.SDL_IGNORE_DEVICES: "0x045E/0x028E", xodk.SDL_MAPPINGS: "0300,theirs,a:b1,"}, False)
mapped = xodk.xemu_pad_environment({xodk.SDL_MAPPINGS: "0300,theirs,a:b1,"}, True)
from_file = xodk.xemu_pad_environment({xodk.SDL_IGNORE_DEVICES: "@/home/user/ignored.txt"}, False)
twice = xodk.xemu_pad_environment(without_pad, False)
check(kept[xodk.SDL_IGNORE_DEVICES] == "0x045E/0x028E," + entry and kept[xodk.SDL_MAPPINGS] == "0300,theirs,a:b1,"
      and mapped[xodk.SDL_MAPPINGS].split("\n")[0] == "0300,theirs,a:b1," and mapped[xodk.SDL_MAPPINGS].count("\n") == 1
      and twice == without_pad,
      "xemu: a person's own ignore list and mappings are kept and added to, and the pad's entry is added once")
check(from_file[xodk.SDL_IGNORE_DEVICES] == "@/home/user/ignored.txt" and not xodk.ignores_virtual_pads(from_file)
      and xodk.ignores_virtual_pads({xodk.SDL_IGNORE_DEVICES: "0x045e/0x028e, 0X1209/0X0001"})
      and not xodk.ignores_virtual_pads({xodk.SDL_IGNORE_DEVICES: "0x1209/0x0002"}) and not xodk.ignores_virtual_pads({}),
      "xemu: an ignore list in a file stays as it is and does not count as ignoring the pads; a list is read whatever its case and spaces")
window_text, pad_text = "[general]\nshow_welcome = false\n", "[input]\nauto_bind = false\n"
configs = {"/a/run/xemu.toml": pad_text, "/b/run/xemu.toml": window_text, "/c/run/xemu.toml": window_text, "/d/run/xemu.toml": window_text}


def xemu_process(pid, folder, environment, program="/usr/bin/xemu"):
    arguments = ["xemu"] + (["-config_path", f"/{folder}/run/xemu.toml", "-qmp", "unix:x"] if folder else [])
    return {"pid": pid, "program": program, "arguments": arguments, "environment": environment}


processes = [
    xemu_process(10, "a", {}),                                    # the pad's own xemu
    xemu_process(11, "b", {xodk.SDL_IGNORE_DEVICES: entry}),      # with a window, started by this tool
    xemu_process(12, "c", {}, "/tmp/.mount_xemu1/usr/bin/xemu"),  # with a window, started without the ignore list
    xemu_process(13, "c", {}, "/opt/xemu-x86_64.AppImage"),       # its AppImage's helper process
    xemu_process(14, None, {"HOME": "/home/user"}),               # xemu's own settings
    xemu_process(15, "d", None),                                  # another user's: its environment cannot be read
    xemu_process(16, "a", {}),                                    # bound to pads by GUID, binding no new ones
    xemu_process(17, "e", {}),                                    # its settings file cannot be read
    xemu_process(18, None, {xodk.SDL_IGNORE_DEVICES: entry}),     # xemu's own settings, ignoring the pads
]
taking = xodk.xemus_taking_pads(processes, 10, configs.get)
check(taking == [(12, "/c/run/xemu.toml"), (14, "xemu's own settings"), (15, "/d/run/xemu.toml"), (17, "/e/run/xemu.toml")],
      f"pad: the xemus named as receiving another xemu's presses bind new controllers and do not ignore the virtual pads ({taking})")
check(xodk.xemus_taking_pads(processes[:2], 10, configs.get) == [] and xodk.xemus_taking_pads([], None, configs.get) == [],
      "pad: no xemu is named when every other one ignores the virtual pads")

# xemu's release for Windows unpacks into the program's folder, over an earlier install.
with tempfile.TemporaryDirectory() as unpack_folder:
    unpack_folder = pathlib.Path(unpack_folder)
    archive = unpack_folder / "xemu.zip.part"
    with zipfile.ZipFile(archive, "w") as release:
        release.writestr("xemu.exe", "the program")
        release.writestr("LICENSE.txt", "the licence")
    target = unpack_folder / "programs" / "xemu" / "xemu.exe"
    target.parent.mkdir(parents=True)
    (target.parent / "old.dll").write_text("from an earlier install")
    xodk.unpack_xemu_zip(archive, target)
    check(sorted(path.name for path in target.parent.iterdir()) == ["LICENSE.txt", "xemu.exe"] and target.read_text() == "the program"
          and sorted(path.name for path in target.parent.parent.iterdir()) == ["xemu"],
          "xemu install: Windows's zip becomes the program's folder, in place of an earlier install's")
    with zipfile.ZipFile(archive, "w") as release:
        release.writestr("xemu-1.2.3/xemu.exe", "in a folder")
    xodk.unpack_xemu_zip(archive, target)
    check(target.read_text() == "in a folder" and not (target.parent / "LICENSE.txt").exists(),
          "xemu install: a zip with its files in one folder is taken the same way")

# make vscode_manual: the paths filled into the files are valid JSON strings on every system (forward slashes).
with tempfile.TemporaryDirectory() as vscode_folder:
    vscode_folder = pathlib.Path(vscode_folder).resolve()
    (vscode_folder / "template").mkdir()
    (vscode_folder / "template" / "launch.json").write_text('{"program": "@DEBUG_BUILD@/main.elf", "sdk": "@XODK_SDK@", "note": "\u2026"}\n', encoding="utf-8")
    title_folder = vscode_folder / "my title"
    saved_say = xodk.say
    xodk.say = lambda text: None
    try:
        xodk.vscode(argparse.Namespace(template=str(vscode_folder / "template"), out=str(title_folder / ".vscode"), sdk=str(vscode_folder / "sdk"),
                                       debug_build=str(title_folder / "build" / "debug" / "bin")))
    finally:
        xodk.say = saved_say
    written = json.loads((title_folder / ".vscode" / "launch.json").read_text(encoding="utf-8"))
    check(written == {"program": "${workspaceFolder}/build/debug/bin/main.elf", "sdk": (vscode_folder / "sdk").as_posix(), "note": "\u2026"},
          f"vscode: the title's debug build and the SDK are written as paths with forward slashes ({written})")

# xemu setup unpacks what gdb loads for the kernel and the extensions, under the names the debugger's library list gives.
with tempfile.TemporaryDirectory() as symbols_folder:
    symbols_folder = pathlib.Path(symbols_folder)
    packed = io.BytesIO()
    with zipfile.ZipFile(packed, "w") as release:
        for name in ("OXOS/bios/bios_v1.2.3-BETA.bin", "OXOS/bios/bios_v1.2.3-BETA_256k.bin", "OXOS/bios/debugger_symbols/oxoskrnl_v1.2.3-BETA.elf",
                     "OXOS/bios/debugger_symbols/oxoskrnl_v1.2.2.elf", "OXOS/extensions/oxos_gdb.xos", "OXOS/extensions/oxos_usb.xos",
                     "OXOS/extensions/oxos_gdb.ini", "OXOS/apps/xodk_dash.xbe"):
            release.writestr(name, name)
    with zipfile.ZipFile(packed) as release:
        xodk.unpack_debugger_symbols(release, "OXOS/bios/bios_v1.2.3-BETA.bin", symbols_folder)
    unpacked = {file.relative_to(symbols_folder).as_posix(): file.read_text() for file in symbols_folder.rglob("*") if file.is_file()}
    check(unpacked == {"symbols/oxoskrnl.elf": "OXOS/bios/debugger_symbols/oxoskrnl_v1.2.3-BETA.elf",
                       "symbols/extensions/oxos_gdb.xos": "OXOS/extensions/oxos_gdb.xos",
                       "symbols/extensions/oxos_usb.xos": "OXOS/extensions/oxos_usb.xos"},
          f"xemu: setup unpacks the BIOS's kernel symbols as oxoskrnl.elf and the extensions' .xos files beside them ({sorted(unpacked)})")

# xemu install (Linux x86-64): the release's AppImage, checked against the SHA-256 GitHub lists for it.
if sys.platform.startswith("linux") and os.uname().machine == "x86_64":
    with tempfile.TemporaryDirectory() as install_folder:
        image = b"an AppImage"
        listed = {"tag_name": "v9.9.9", "assets": [
            {"name": "xemu-9.9.9-x86_64.AppImage", "size": len(image), "browser_download_url": "https://xemu.invalid/xemu.AppImage",
             "digest": "sha256:" + hashlib.sha256(image).hexdigest()}]}
        saved_urlopen, saved_fail = urllib.request.urlopen, xodk.fail

        def refuse(message):
            raise RuntimeError(message)
        urllib.request.urlopen = lambda request, timeout=None: io.BytesIO(
            json.dumps(listed).encode() if request.full_url.startswith(xodk.XEMU_RELEASES) else image)
        xodk.fail = refuse
        try:
            target = pathlib.Path(install_folder) / "bin" / "xemu"
            try:
                xodk.xemu_install(argparse.Namespace(version="latest", to=str(target)))
                outcome = "no error"
            except Exception as error:
                outcome = f"{type(error).__name__}: {error}"
            check(outcome == "no error" and target.read_bytes() == image and os.access(target, os.X_OK),
                  f"xemu: install saves the release's AppImage as an executable ({outcome})")
            listed["assets"][0]["digest"] = "sha256:" + "0" * 64
            try:
                xodk.xemu_install(argparse.Namespace(version="latest", to=str(target.with_name("other"))))
                outcome = "no error"
            except Exception as error:
                outcome = f"{type(error).__name__}: {error}"
            check("is not the" in outcome and not target.with_name("other").exists() and not target.with_name("other.part").exists(),
                  f"xemu: install refuses an AppImage whose SHA-256 is not the one GitHub lists ({outcome[:60]})")
        finally:
            urllib.request.urlopen, xodk.fail = saved_urlopen, saved_fail

# xemu's disk: the debugger is turned on, and oxos_usb too where the PC drives the controller through OXOS's remote pad.
shipped = ("; which extensions load\r\n[oxos_igs]\r\nextension = oxos_igs.xos\r\nenabled = yes\r\n\r\n[oxos_gdb]\r\nextension = oxos_gdb.xos\r\n"
           "enabled = no\r\n\r\n[oxos_usb]\r\nextension = oxos_usb.xos\r\nenabled = no\r\nlogging_enabled = no\r\n")
uinput_pad = xodk.xemu_extensions_ini(shipped, remote_pad=False)
remote_pad = xodk.xemu_extensions_ini(shipped, remote_pad=True)
check(xodk.ini_section_values(uinput_pad, "oxos_gdb").get("enabled") == "yes" and xodk.ini_section_values(uinput_pad, "oxos_usb").get("enabled") == "no"
      and xodk.ini_section_values(uinput_pad, "oxos_igs").get("enabled") == "yes",
      "xemu: setup turns the debugger on and leaves the other extensions as the disk has them")
check(xodk.ini_section_values(remote_pad, "oxos_gdb").get("enabled") == "yes"
      and xodk.ini_section_values(remote_pad, "oxos_usb") == {"extension": "oxos_usb.xos", "enabled": "yes", "logging_enabled": "no"}
      and xodk.ini_section_values(xodk.xemu_extensions_ini("", remote_pad=True), "oxos_usb") == {"extension": "oxos_usb.xos", "enabled": "yes"},
      "xemu: for the remote pad setup turns oxos_usb on as well, in a disk's own file or a new one")

# xemu's disk: XODK Dash is the dashboard the kernel starts and a disc starts at power-on, with the file's other lines kept.
fresh = xodk.with_xemu_boot_settings("")
merged = xodk.with_xemu_boot_settings("[dashboard]\r\ndashboard_1 = C:\\other.xbe\r\ndashboard_2 = C:\\second.xbe\r\n"
                                      "[compatibility]\r\nlaunch_dvd_at_boot = no\r\nskip_disk_check = yes\r\n")
check(xodk.ini_section_values(fresh, "dashboard").get("dashboard_1") == xodk.DASH_PATH
      and xodk.ini_section_values(fresh, "compatibility").get("launch_dvd_at_boot") == "yes",
      "xemu: a disk without settings gets XODK Dash as its dashboard and starts a disc at power-on")
check(xodk.ini_section_values(merged, "dashboard") == {"dashboard_1": xodk.DASH_PATH, "dashboard_2": "C:\\second.xbe"}
      and xodk.ini_section_values(merged, "compatibility") == {"launch_dvd_at_boot": "yes", "skip_disk_check": "yes"},
      f"xemu: a disk's own settings keep their other lines ({merged!r})")
launcher_disc = xodk.with_xemu_boot_settings("[dashboard]\r\ndashboard_1 = C:\\other.xbe\r\n", None)
check(xodk.ini_section_values(launcher_disc, "dashboard") == {"dashboard_1": "C:\\other.xbe"}
      and xodk.ini_section_values(launcher_disc, "compatibility").get("launch_dvd_at_boot") == "yes",
      "xemu: with the launcher as the disc the dashboard list stays and the disc starts at power-on")

# xemu setup's OXOS releases: published ones with an xemu disk, newest first, pre-releases included.
listing = [{"tag_name": "v9.9.9", "draft": True, "assets": [{"name": "oxos_v9.9.9_xemu_disk.zip"}]},
           {"tag_name": "v0.6.11-BETA", "prerelease": True, "published_at": "2026-12-19T08:00:00Z",
            "assets": [{"name": "oxos_v0.6.11-BETA.zip"}, {"name": "oxos_v0.6.11-BETA_xemu_disk.zip"}]},
           {"tag_name": "v0.6.10", "prerelease": False, "published_at": "2026-12-13T08:00:00Z", "assets": [{"name": "oxos_v0.6.10_xemu_disk.zip"}]},
           {"tag_name": "v0.6.5", "prerelease": False, "published_at": "2026-12-01T08:00:00Z", "assets": [{"name": "oxos_v0.6.5.zip"}]}]
usable = xodk.oxos_releases_with_xemu_disk(listing)
check(usable == [{"tag": "v0.6.11-BETA", "prerelease": True, "published": "2026-12-19"},
                 {"tag": "v0.6.10", "prerelease": False, "published": "2026-12-13"}],
      f"xemu: the releases to set up from are the published ones with an xemu disk, a pre-release first when it is the newest ({usable!r})")

# A capture whose title cannot be read says why: held for gdb, or another program than the symbols' runs.
held = xodk.profile_unreadable_title({"title_name": "memory", "held": "1"}, "build/debug/bin/main.exe", "0 bytes")
check("memory is held for gdb" in held and "make run" in held, f"profile: a capture of a title held for gdb says to start it without the wait ({held!r})")
other = xodk.profile_unreadable_title({"title_name": "XODK Dash", "held": "0"}, "build/bin/main.exe", "0 bytes")
check("XODK Dash" in other and "build/bin/main.exe" in other and "held" not in other,
      f"profile: a capture while another program runs names it and the symbols ({other!r})")

# The title's other build, tried when the console runs it and not the one whose symbols were given.
check(xodk.other_build("title/build/bin/main.exe") == pathlib.Path("title/build/debug/bin/main.exe")
      and xodk.other_build("title/build/debug/bin/main.exe") == pathlib.Path("title/build/bin/main.exe")
      and xodk.other_build("somewhere/main.exe") is None,
      "profile: a title's release and debug builds name each other, and a main.exe outside build/ has no other build")

# An xemu that exits during setup: the report names both logs and quotes the end of the ones there are.
with tempfile.TemporaryDirectory() as run_folder:
    run_folder = pathlib.Path(run_folder)
    (run_folder / "xemu.log").write_text("\n".join(f"line {number}" for number in range(20)) + "\n")
    report = xodk.xemu_exit_report(run_folder)
    check(str(run_folder / "serial.log") in report and "line 19" in report and "line 12" in report and "line 11" not in report
          and "serial.log ends with" not in report,
          f"xemu: a setup whose xemu exits names its logs and quotes the last lines of xemu.log ({report!r})")
    (run_folder / "xemu.log").write_text("GL_VENDOR: VMware, Inc.\nGL_RENDERER: SVGA3D; build: RELEASE;  LLVM;\n")
    check("virtual machine" in xodk.xemu_exit_report(run_folder), "xemu: the report of an xemu that exited names a virtual machine's OpenGL")
    (run_folder / "xemu.log").write_text("GL_VENDOR: NVIDIA Corporation\nGL_RENDERER: GeForce RTX 3060/PCIe/SSE2\n")
    check("virtual machine" not in xodk.xemu_exit_report(run_folder), "xemu: a GPU's own OpenGL is not taken for a virtual machine's")

# xemu delete: the files setup and start wrote go, with the folders that leaves empty; a file xodk did not write stays
# with its folder; an xemu that runs is refused and loses nothing.
with tempfile.TemporaryDirectory() as instances:
    instance = pathlib.Path(instances).resolve() / "instance"
    written = ["bios.bin", "hdd.qcow2", "eeprom.bin", "launcher.iso", "run/xemu.pid", "run/status.json", "run/xemu.toml", "run/xemu.log",
               "run/serial.log", "run/pad.pid", "downloads/oxos_v0.6.11-BETA.zip", "downloads/oxos_v0.6.11-BETA_xemu_disk.zip",
               "setup.unfinished", "symbols/oxoskrnl.elf", "symbols/extensions/oxos_gdb.xos", "symbols/extensions/oxos_usb.xos"]
    others = ["notes.txt", "downloads/another.zip", "symbols/mine.elf"]

    def files_of(folder):
        return sorted(path.relative_to(folder).as_posix() for path in folder.rglob("*") if path.is_file())

    def fill(names):
        for name in names:
            (instance / name).parent.mkdir(parents=True, exist_ok=True)
            (instance / name).write_text("")

    saved_say, saved_fail, saved_running = xodk.say, xodk.fail, xodk.running_pid
    said = []
    try:
        xodk.say = said.append

        def refuse(message):
            raise RuntimeError(message)
        xodk.fail = refuse
        fill(written + others)
        xodk.running_pid = lambda pid_file: 4242 if pid_file.name == "xemu.pid" else None
        try:
            xodk.xemu_delete(argparse.Namespace(folder=str(instance)))
            refused = ""
        except RuntimeError as error:
            refused = str(error)
        check("xemu stop" in refused and files_of(instance) == sorted(written + others),
              f"xemu delete: an xemu that runs is refused and keeps its files ({refused!r})")
        xodk.running_pid = lambda pid_file: None
        xodk.xemu_delete(argparse.Namespace(folder=str(instance)))
        check(files_of(instance) == sorted(others) and not (instance / "run").exists() and "notes.txt" in said[-1],
              f"xemu delete: only the files xodk wrote go, and the others are named ({files_of(instance)}, {said[-1:]!r})")
        for name in others:
            (instance / name).unlink()
        fill(written + [".DS_Store", "run/.DS_Store"])
        xodk.xemu_delete(argparse.Namespace(folder=str(instance)))
        check(not instance.exists() and pathlib.Path(instances).exists(),
              "xemu delete: a folder with nothing else in it goes too, the Finder's .DS_Store with it")
        fill(written + ["notes.txt", ".DS_Store"])
        xodk.xemu_delete(argparse.Namespace(folder=str(instance)))
        check(files_of(instance) == [".DS_Store", "notes.txt"], f"xemu delete: a .DS_Store beside other files stays ({files_of(instance)})")
        shutil.rmtree(instance)
        fill(written)
        saved_unlink = pathlib.Path.unlink

        def unlink_unless_held(path, missing_ok=False):
            if path.name == "hdd.qcow2":
                raise PermissionError(13, "The process cannot access the file because it is being used by another process")
            saved_unlink(path, missing_ok=missing_ok)
        pathlib.Path.unlink = unlink_unless_held
        try:
            xodk.xemu_delete(argparse.Namespace(folder=str(instance)))
            held = ""
        except RuntimeError as error:
            held = str(error)
        finally:
            pathlib.Path.unlink = saved_unlink
        check("hdd.qcow2" in held and "could not be deleted" in held and (instance / "hdd.qcow2").exists(),
              f"xemu delete: a file a program holds open is named ({held!r})")
        xodk.xemu_delete(argparse.Namespace(folder=str(instance)))
        check(not instance.exists(), "xemu delete: run again once the file is free, it deletes the rest")
        xodk.xemu_delete(argparse.Namespace(folder=str(instance)))
        check(said[-1].startswith("no xemu instance"), f"xemu delete: a folder without an instance is left as it is ({said[-1]!r})")
    finally:
        xodk.say, xodk.fail, xodk.running_pid = saved_say, saved_fail, saved_running

print(f"xodk_tool_host: done, {failures} failed", flush=True)
sys.exit(1 if failures else 0)
