#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""The remote debugging test: VS Code's configurations (the manual path, vscode/manual/) against xemu as a console,
scripted. Each run boots xemu once in a work folder of its own (tests/common/xemu_console.py: OXOS's debugger and the
launcher written onto a disk copy before the boot, offscreen, free ports), so runs can go side by side. Each
configuration's preLaunchTask runs as tasks.json has it (make with the settings in its environment), then gdb-multiarch
with the configuration's setupCommands and server address, driven by debugger_checks.py:

  debug     "XODK: debug on the console": build, deploy through the launcher's FTP server (active mode), the title
            waiting for gdb; a breakpoint set before the title runs, a step, variables, the title's network through the
            debugger's card while gdb stays connected, its second launch (title to title), the access violation stop.
  attach    "XODK: attach to the console", in the same boot: the wait task, then gdb attaches to what runs.
  emulator  the extra in sdk/docs/debugging.md: the title's disc under xemu's own GDB server (a boot of its own).

    python3 -I tests/remote_debugging/run_debugger_test.py [--only debug] [--bios B --debugger XOS ...]
The prepare options name OXOS's files (default OXOS's release build; tests/common/xemu_console.py)."""

import argparse
import json
import os
import pathlib
import re
import socket
import subprocess
import sys
import tempfile
import threading

HERE = pathlib.Path(__file__).resolve().parent
XODK = HERE.parent.parent
sys.path.insert(0, str(XODK / "tests" / "common"))
import xemu_console  # noqa: E402

TEMPLATES = XODK / "build" / "sdk" / "xodk" / "vscode" / "manual"
DEBUG_OUTPUT = XODK / "build" / "tests" / "remote_debugging" / "debug"
DEBUG_BUILD = DEBUG_OUTPUT / "bin"
SETTINGS = {"xodk.deployFolder": "", "xodk.serialBridge": "localhost:2159",
            "xodk.oxosSymbols": f"{xemu_console.OXOS}/build/kernel/release:{xemu_console.OXOS}/build/kernel/extensions/oxos_gdb",
            "xodk.gdbPath": "/usr/bin/gdb-multiarch"}
CONFIGURATIONS = {"debug": "XODK: debug on the console", "attach": "XODK: attach to the console"}


def emulator_configuration(address):
    """The extra configuration sdk/docs/debugging.md gives for xemu's own GDB server."""
    return {"name": "XODK: debug in xemu (emulator GDB)", "program": "@DEBUG_BUILD@/main.elf", "miDebuggerPath": "${config:xodk.gdbPath}",
            "miDebuggerServerAddress": address, "setupCommands": [{"text": "set confirm off"}, {"text": "set remotetimeout 10"}, {"text": "set sysroot"}]}


def read_json(path):
    return json.loads(re.sub(r"^\s*//.*$", "", path.read_text(), flags=re.M))


def substitute(text):
    for key, value in SETTINGS.items():
        text = text.replace("${config:" + key + "}", value)
    return text.replace("${workspaceFolder}", str(HERE)).replace("@DEBUG_BUILD@", str(DEBUG_BUILD))


def run_task(label, environment):
    """Runs a task as tasks.json has it: make in the title's folder with the settings in its environment."""
    for task in read_json(TEMPLATES / "tasks.json")["tasks"]:
        if task["label"] == label:
            task_environment = dict(environment, **{key: substitute(value) for key, value in task["options"]["env"].items()})
            command = ["make", "-C", str(HERE)] + [substitute(argument) for argument in task["args"]]
            return subprocess.run(command, env=task_environment, timeout=300).returncode == 0
    raise KeyError(label)


def serve_echo(server, stop):
    """The PC's echo server the title talks to through xemu's network (10.0.2.2 and the server's port)."""
    with server:
        while not stop.is_set():
            try:
                connection, _ = server.accept()
            except socket.timeout:
                continue
            with connection:
                connection.settimeout(5)
                try:
                    connection.sendall(connection.recv(64))
                except OSError:
                    pass


def run_gdb(flow, entry):
    commands = [substitute(command["text"]) for command in entry["setupCommands"] if not command["text"].startswith("-")]
    command = [substitute(entry["miDebuggerPath"]), "-nx", "-batch", "-q"]
    for text in commands:
        command += ["-ex", text]
    target = ("extended-remote " if entry.get("useExtendedRemote") else "remote ") + substitute(entry["miDebuggerServerAddress"])
    command += ["-ex", "set pagination off", "-ex", f"python FLOW = '{flow}'", "-ex", f"python TARGET = '{target}'",
                "-x", str(HERE / "debugger_checks.py"), substitute(entry["program"])]
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=300)
        output = result.stdout + result.stderr
    except subprocess.TimeoutExpired as expired:
        output = (expired.stdout or b"").decode(errors="replace") + "\nremote_debugging: FAIL gdb timed out\n"
    lines = [line for line in output.splitlines() if line.startswith("remote_debugging:")]
    print("\n".join(lines), flush=True)
    if not any("remote_debugging: done" in line for line in lines):
        print(output[-3000:], flush=True)
    return sum("FAIL" in line for line in lines) + (0 if any("done" in line for line in lines) else 1)


def run_flow(flow, environment, status):
    if flow == "emulator":
        print("=== XODK: debug in xemu (emulator GDB) (the README's extra)", flush=True)
        return run_gdb(flow, emulator_configuration(status["emulatorGdbAddress"]))
    entry = next(item for item in read_json(TEMPLATES / "launch.json")["configurations"] if item["name"] == CONFIGURATIONS[flow])
    print(f"=== {entry['name']}", flush=True)
    if not run_task(entry["preLaunchTask"], environment):
        print(f"remote_debugging: FAIL the task {entry['preLaunchTask']}", flush=True)
        return 1
    return run_gdb(flow, entry)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--only", choices=["attach", "debug", "emulator"])
    parser.add_argument("--window", action="store_true", help="show xemu's window (by default it runs offscreen)")
    for name, default in xemu_console.DEFAULTS.items():
        parser.add_argument("--" + name.replace("_", "-"), default=str(default))
    arguments = parser.parse_args()
    environment = dict(os.environ)
    # The PC's echo server on a free port, which the title reads from its disc (echo_port.txt).
    server = socket.create_server(("127.0.0.1", 0))
    server.settimeout(0.5)
    echo_port = server.getsockname()[1]
    stop = threading.Event()
    threading.Thread(target=serve_echo, args=(server, stop), daemon=True).start()
    flows = [arguments.only] if arguments.only else ["debug", "attach", "emulator"]
    failures = 0
    work = pathlib.Path(tempfile.mkdtemp(prefix="xodk_remote_debugging_"))
    try:
        xemu_console.prepare(work, arguments.bios, arguments.debugger, arguments.launcher_iso, arguments.launcher_xbe, arguments.base_disk)
        built = subprocess.run(["make", "-C", str(HERE), "-j8", "XODK_DEBUG=yes"], env=environment, timeout=600, capture_output=True)
        if built.returncode != 0:
            print("remote_debugging: FAIL the build", built.stdout.decode()[-2000:], flush=True)
            return 1
        (DEBUG_OUTPUT / "xbox" / "echo_port.txt").write_text(str(echo_port))
        console_flows = [flow for flow in flows if flow != "emulator"]
        if console_flows:
            # One boot for the console flows: xemu as a console, as a developer starts it before F5.
            status = xemu_console.start(work, window=arguments.window)
            SETTINGS.update({key: status[key] for key in ("xodk.consoleAddress", "xodk.ftpAddress", "xodk.ftpActiveAddress")})
            for flow in console_flows:
                failures += run_flow(flow, environment, status)
            xemu_console.stop(work)
        if "emulator" in flows:
            made = subprocess.run(["make", "-C", str(HERE), "-j8", "XODK_DEBUG=yes", "iso"], env=environment, timeout=600, capture_output=True)
            if made.returncode != 0:
                print("remote_debugging: FAIL the disc image", flush=True)
                return 1
            status = xemu_console.start(work, iso=DEBUG_OUTPUT / "Remote_debugging_test" / "Remote_debugging_test.iso", emulator_gdb=True, window=arguments.window)
            failures += run_flow("emulator", environment, status)
    finally:
        xemu_console.stop(work)
        stop.set()
        subprocess.run(["rm", "-rf", str(work)], timeout=60)
    print(f"[remote debugging test: {failures} failed]", flush=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
