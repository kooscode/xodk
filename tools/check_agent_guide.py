#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors

"""Checks the SDK's guide for coding agents (sdk/AGENTS.md and the pages in sdk/agents/, shipped as xodk/AGENTS.md and xodk/agents/; xodk/CLAUDE.md imports AGENTS.md) against the SDK it describes, so a
release never ships a guide that points at things that are gone: every file and folder it names exists in the staged SDK,
every sample it names is one, every XODK_ setting is one xodk.mk or the docs define, every xodk:: namespace is declared in
the shipped headers, and every `xodk` command and `make` target it names exists. Prints each problem and exits 1 if
there is one.

    check_agent_guide.py GUIDE SDK_FOLDER XODK_TOOL
"""

import pathlib
import re
import sys


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    guide_path, sdk, tool = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2]), pathlib.Path(sys.argv[3])
    guide = guide_path.read_text(encoding="utf-8")
    problems = []

    # Files and folders: markdown links and backticked paths relative to the SDK folder (or to its parent, for ../), or
    # to the guide's own folder in the SDK (a page in agents/ links ../docs/ui.md).
    parts = guide_path.resolve().parts
    guide_folder = sdk.joinpath(*parts[len(parts) - parts[::-1].index("sdk"):-1]) if "sdk" in parts else sdk
    names = set(re.findall(r"\]\(([^)#\s]+)", guide))
    names |= {name for name in re.findall(r"`((?:\.\./)?(?:docs|samples|bin|tools|include|lib|share|vscode)/[^`\s]*)`", guide)}
    names |= {name for name in re.findall(r"`([A-Z_]+\.md)`", guide)}
    for name in sorted(names):
        if name.startswith(("http://", "https://")):
            continue
        # A host tool in bin/ is NAME.exe in an SDK built on Windows.
        if not any((folder / (name + suffix)).exists() for folder in (sdk, guide_folder) for suffix in ("", ".exe")):
            problems.append(f"names {name}, which is not in the SDK")

    # Samples named in the table: `section/name` or a bare name in the same cell as one.
    sample_names = {path.name for path in (sdk / "samples").glob("*/*") if (path / "Makefile").exists()}
    if "## 10." in guide:
        sample_table = guide.split("## 10.", 1)[1].split("## 11.", 1)[0]
        for row in re.findall(r"^\| [^|]+ \| ([^|]+) \|$", sample_table, re.M):
            for name in re.findall(r"`([^`]+)`", row):
                if name.split("/")[-1] not in sample_names:
                    problems.append(f"names the sample {name}, which does not exist")

    # Settings and hints.
    known = (sdk / "xodk.mk").read_text(encoding="utf-8") + "".join(page.read_text(encoding="utf-8") for page in (sdk / "docs").glob("*.md"))
    for setting in sorted(set(re.findall(r"\bXODK_[A-Z0-9_]+\b", guide))):
        if setting not in known:
            problems.append(f"names the setting {setting}, which neither xodk.mk nor docs/ define")

    # Namespaces.
    headers = "".join(path.read_text(encoding="utf-8", errors="replace") for path in (sdk / "include" / "xodk").rglob("*.hpp"))
    declared = set(re.findall(r"namespace (xodk(?:::\w+)*)", headers))
    for namespace in sorted(set(re.findall(r"\b(xodk(?:::[a-z_]+)+)", guide))):
        if namespace not in declared and not any(item.startswith(namespace + "::") for item in declared):
            problems.append(f"names {namespace}, which no shipped header declares")

    # The xodk tool's commands, and make targets.
    tool_text = tool.read_text(encoding="utf-8")
    commands = set(re.findall(r'add_parser\("([a-z-]+)"', tool_text)) | set(re.findall(r'\("([a-z-]+)", [a-z_]+\)', tool_text))
    # Only console and xemu take a subcommand; for the others the next word is an argument.
    for command, subcommand in sorted(set(re.findall(r"\bxodk ([a-z-]+)(?: ([a-z-]+))?", guide))):
        for word in (command, subcommand if command in ("console", "xemu") else ""):
            if word and word not in commands:
                problems.append(f"names the command `xodk ... {word}`, which bin/xodk does not have")
    targets = set(re.findall(r"^([a-z_]+):", (sdk / "xodk.mk").read_text(encoding="utf-8"), re.M))
    for line in re.findall(r"^\.PHONY:(.*)$", (sdk / "xodk.mk").read_text(encoding="utf-8"), re.M):
        targets |= set(line.split())
    for target in sorted(set(re.findall(r"`make ([a-z_]+)", guide))):
        if target not in targets:
            problems.append(f"names `make {target}`, which xodk.mk does not have")

    for problem in problems:
        print(f"{guide_path}: {problem}")
    if problems:
        sys.exit(1)
    print(f"{guide_path}: every file, sample, setting, namespace, command and target it names exists")


if __name__ == "__main__":
    main()
