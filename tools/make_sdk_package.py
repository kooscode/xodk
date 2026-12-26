#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Zip the SDK package (make package, make/sdk.mk).

usage: make_sdk_package.py PACKAGE_FOLDER OUT_ZIP

PACKAGE_FOLDER's README.md, LICENSE, xodk/, vscode_extension/ and hello_world/ go in under one folder named after OUT_ZIP
(xodk_v0.1.0_linux_x86_64/), leaving out build output (any folder named build), VS Code folders (.vscode), Python's
caches (__pycache__) and the staging stamps. Entries are sorted and carry a fixed time, so the same SDK always gives
the same zip; executables keep their mode. Fails when a file names a folder of this PC (the home folder, or the first
two folders of the tree's own path): a path that got into a recorded file or a build output. Prints the zip's SHA-256.
"""
import hashlib
import os
import stat
import sys
import zipfile

FIXED_TIME = (2026, 1, 1, 0, 0, 0)
LEFT_OUT_FILES = {".xodk_staged", ".xodk_staged_headers", ".xodk_installed"}


SHIPPED = ("README.md", "AGENTS.md", "LICENSE", "xodk", "vscode_extension", "hello_world")


def files_to_ship(package):
    shipped = []
    for name in SHIPPED:
        path = os.path.join(package, name)
        if not os.path.exists(path):
            sys.exit(f"make_sdk_package.py: {path} is missing")
        if os.path.isfile(path):
            shipped.append(path)
            continue
        shipped += files_in(path)
    return shipped


def files_in(top):
    shipped = []
    for folder, subfolders, files in os.walk(top):
        subfolders[:] = sorted(name for name in subfolders if name not in ("build", ".vscode", "__pycache__"))
        for name in sorted(files):
            if name not in LEFT_OUT_FILES:
                shipped.append(os.path.join(folder, name))
    return shipped


def folders_of_this_pc(package_folder):
    """The paths no shipped file may hold: the home folder, and the first two folders of the package folder's path."""
    parts = os.path.realpath(package_folder).split(os.sep)
    named = {os.path.expanduser("~"), os.sep.join(parts[:3])}
    return sorted(path.encode() for path in named if path.count(os.sep) >= 2)


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.split("\n\n")[1])
    package_folder, out = sys.argv[1:3]
    local_folders = folders_of_this_pc(package_folder)
    naming_this_pc = []
    root = os.path.splitext(os.path.basename(out))[0] + "/"
    temporary = out + ".part"
    with zipfile.ZipFile(temporary, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as package:
        for path in files_to_ship(package_folder):
            entry = zipfile.ZipInfo(root + os.path.relpath(path, package_folder).replace(os.sep, "/"), FIXED_TIME)
            mode = os.stat(path).st_mode
            entry.external_attr = ((0o755 if mode & stat.S_IXUSR else 0o644) | stat.S_IFREG) << 16
            entry.compress_type = zipfile.ZIP_DEFLATED
            with open(path, "rb") as source:
                content = source.read()
            if any(folder in content for folder in local_folders):
                naming_this_pc.append(os.path.relpath(path, package_folder))
            package.writestr(entry, content)
    if naming_this_pc:
        os.remove(temporary)
        sys.exit("make_sdk_package.py: these files name a folder of this PC (" + ", ".join(folder.decode() for folder in local_folders)
                 + "):\n  " + "\n  ".join(naming_this_pc))
    os.replace(temporary, out)
    with open(out, "rb") as package:
        print(f"{hashlib.sha256(package.read()).hexdigest()}  {os.path.basename(out)}")


if __name__ == "__main__":
    main()
