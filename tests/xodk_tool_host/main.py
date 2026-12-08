#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The xodk tool's pieces that need no console (tools/xodk/xodk.py): settings from local.mk and XODK_TARGET=xemu, the INI
edits `console setup` makes, the log's --grep filter and late answers, and the status line's parsing."""
import importlib.util
import io
import json
import os
import pathlib
import socket
import sys
import tempfile
import threading
import time

TOOL = pathlib.Path(__file__).resolve().parents[2] / "tools" / "xodk" / "xodk.py"
specification = importlib.util.spec_from_file_location("xodk_tool", TOOL)
xodk = importlib.util.module_from_spec(specification)
specification.loader.exec_module(xodk)
failures = 0


def check(condition, what):
    global failures
    print(f"xodk_tool_host: {'PASS' if condition else 'FAIL'} {what}", flush=True)
    failures += 0 if condition else 1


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
pending = bytearray()
for piece in (b"kernel: x\ntitle: fr", b"ame 1\nkernel: y\nti", b"tle: frame 2\n"):
    xodk.write_log_text(piece, "title:", pending)
sys.stdout = sys.__stdout__
printed = out.getvalue()
check(printed == b"title: frame 1\ntitle: frame 2\n", f"--grep prints whole matching lines ({printed!r})")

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

status = xodk.parse_status_line("oxos_gdb name=a ip=1.2.3.4 port=2159 attached=1 peer=1.2.3.5 waiting=0 held=1 kernel=0.6.8 "
                                "title_id=584F0001 title_name=My%20Title title=\\Device\\Harddisk0\\Partition1\\XODK-DEV\\a b\\default.xbe")
check(status.get("held") == "1" and status.get("peer") == "1.2.3.5" and status.get("title_name") == "My Title"
      and status.get("title", "").endswith("a b\\default.xbe"), "the status line with peer, held and a title path with spaces")

# A copy of the tool on its own (VS Code's extension carried one without isonator.py) still runs its other commands.
import shutil
import subprocess
with tempfile.TemporaryDirectory() as folder:
    shutil.copy(TOOL, folder)
    alone = subprocess.run([sys.executable, "-I", os.path.join(folder, "xodk.py"), "status", "--help"], capture_output=True, text=True, timeout=60)
    check(alone.returncode == 0, f"the tool runs without isonator.py beside it ({alone.stderr.strip()[-200:]})")

print(f"xodk_tool_host: done, {failures} failed", flush=True)
sys.exit(1 if failures else 0)
