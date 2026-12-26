#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""Copy files and folders into the SDK being staged (make/sdk.mk), on any host system.

usage: stage_files.py [--delete] [--exclude NAME]... SOURCE... DESTINATION

Each SOURCE folder's content is merged into the DESTINATION folder (made when missing); a SOURCE file is copied into it
under its own name. A file is copied only when its size or modification time differs from the staged one, and keeps its
source's time and mode, so staging again rebuilds nothing. --exclude leaves out every file or folder of that name, at
any depth (a shell pattern such as *.in; a trailing / matches folders only). --delete removes what DESTINATION holds
and no SOURCE has, except excluded names: a sample's build/ folder stays.
"""
import fnmatch
import os
import shutil
import sys


def parse_arguments(arguments):
    delete = False
    excludes = []
    paths = []
    position = 0
    while position < len(arguments):
        argument = arguments[position]
        if argument == "--delete":
            delete = True
        elif argument == "--exclude" and position + 1 < len(arguments):
            position += 1
            excludes.append(arguments[position])
        elif argument.startswith("--"):
            sys.exit(f"stage_files.py: unknown option {argument}")
        else:
            paths.append(argument)
        position += 1
    if len(paths) < 2:
        sys.exit(__doc__.split("\n\n")[1])
    return delete, excludes, paths[:-1], paths[-1]


def is_excluded(name, is_folder, excludes):
    for pattern in excludes:
        if pattern.endswith("/"):
            if is_folder and fnmatch.fnmatchcase(name, pattern[:-1]):
                return True
        elif fnmatch.fnmatchcase(name, pattern):
            return True
    return False


def same_file(source, destination):
    try:
        staged = os.stat(destination)
    except OSError:
        return False
    original = os.stat(source)
    # Whole seconds: some file systems keep less of the time than the source's does.
    return os.path.isfile(destination) and staged.st_size == original.st_size and int(staged.st_mtime) == int(original.st_mtime)


def copy_file(source, destination):
    if same_file(source, destination):
        return
    if os.path.isdir(destination) and not os.path.islink(destination):
        shutil.rmtree(destination)
    shutil.copy2(source, destination)


def merge_folder(source, destination, excludes, kept):
    """Copies source's content into destination, adding every staged path under destination to kept."""
    os.makedirs(destination, exist_ok=True)
    with os.scandir(source) as entries:
        for entry in sorted(entries, key=lambda entry: entry.name):
            is_folder = entry.is_dir()
            if is_excluded(entry.name, is_folder, excludes):
                continue
            target = os.path.join(destination, entry.name)
            kept.add(target)
            if is_folder:
                if os.path.isfile(target) or os.path.islink(target):
                    os.remove(target)
                merge_folder(entry.path, target, excludes, kept)
            else:
                copy_file(entry.path, target)


def delete_extra(destination, excludes, kept):
    with os.scandir(destination) as entries:
        for entry in list(entries):
            is_folder = entry.is_dir(follow_symlinks=False)
            if is_excluded(entry.name, is_folder, excludes):
                continue
            if entry.path not in kept:
                if is_folder:
                    shutil.rmtree(entry.path)
                else:
                    os.remove(entry.path)
            elif is_folder:
                delete_extra(entry.path, excludes, kept)


def main():
    delete, excludes, sources, destination = parse_arguments(sys.argv[1:])
    destination = os.path.normpath(destination)
    kept = set()
    os.makedirs(destination, exist_ok=True)
    for source in sources:
        if os.path.isdir(source):
            merge_folder(os.path.normpath(source), destination, excludes, kept)
        elif os.path.isfile(source):
            target = os.path.join(destination, os.path.basename(source))
            kept.add(target)
            copy_file(source, target)
        else:
            sys.exit(f"stage_files.py: {source} is missing")
    if delete:
        delete_extra(destination, excludes, kept)


if __name__ == "__main__":
    main()
