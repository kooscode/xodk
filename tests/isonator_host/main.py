#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""xodk isonator on the build machine (tools/xodk/isonator.py): an XISO built from a title's folder reads back the same
(nested folders, empty files, names that sort differently by case), a split image's parts join up, the launcher carries
the title's certificate and title image and is recognised (OXOS's older launchers too), and a title's own default.xbe is
never replaced without --force. Needs the SDK's launcher (make isonator)."""
import argparse
import importlib.util
import os
import pathlib
import sys
import tempfile

XODK = pathlib.Path(__file__).resolve().parents[2]
specification = importlib.util.spec_from_file_location("isonator", XODK / "tools" / "xodk" / "isonator.py")
isonator = importlib.util.module_from_spec(specification)
specification.loader.exec_module(isonator)
TEMPLATE = XODK / "build" / "sdk" / "xodk" / "tools" / "isonator" / "isonator_launcher.xbe"
TITLE_XBE = XODK / "build" / "tests" / "isonator" / "xbox" / "default.xbe"
failures = 0


def check(condition, what):
    global failures
    print(f"isonator_host: {'PASS' if condition else 'FAIL'} {what}", flush=True)
    failures += 0 if condition else 1


def arguments(*words):
    parser = argparse.ArgumentParser()
    isonator.add_arguments(parser)
    return parser.parse_args(list(words))


def fails(run):
    try:
        run()
    except SystemExit:
        return True
    return False


folder = pathlib.Path(tempfile.mkdtemp(prefix="isonator_host_"))
for needed in (TEMPLATE, TITLE_XBE):
    if not needed.is_file():
        sys.exit(f"isonator_host: {needed} is missing (make isonator, and make -C tests/isonator)")

# A title's folder: its XBE with a title image section added, nested folders and files of every size class.
source = folder / "My Title"
(source / "media" / "sub").mkdir(parents=True)
title = isonator.Xbe(TITLE_XBE.read_bytes(), "title")
title.add_section(isonator.TITLE_IMAGE, 0, b"picture" * 100)
(source / "default.xbe").write_bytes(bytes(title.data))
(source / "media" / "empty.bin").write_bytes(b"")
(source / "media" / "sub" / "b.txt").write_bytes(b"b" * 5000)
(source / "media" / "A.txt").write_bytes(os.urandom(70000))
(source / "zeta.dat").write_bytes(b"z")
isonator.run(arguments(str(source), "-o", str(folder / "out"), "--verify", "--launcher", str(TEMPLATE)))
built = folder / "out" / "My Title"
image = isonator.Image(str(built / "My Title.iso"))
names = sorted(path for path, _, _, _ in image.walk())
check(names == ["default.xbe", "media", "media/A.txt", "media/empty.bin", "media/sub", "media/sub/b.txt", "zeta.dat"], f"every file in the XISO ({names})")
check(image.read_file("media/A.txt") == (source / "media" / "A.txt").read_bytes(), "a file reads back the same")
image.close()

launcher = isonator.Xbe((built / "default.xbe").read_bytes(), "launcher")
check(launcher.title_id == title.title_id and launcher.title_name == title.title_name, "the launcher carries the title's ID and name")
check(launcher.section_data(isonator.TITLE_IMAGE) == b"picture" * 100, "the launcher carries the title image")
check(isonator.is_launcher((built / "default.xbe").read_bytes()), "the launcher is recognised as one")
check(isonator.is_launcher(b"XBEH" + b"\0" * 64 + b"OXOS ISO launcher"), "OXOS's older launchers are recognised too")

# A second run updates its own launcher; a title's own default.xbe is kept without --force.
isonator.run(arguments(str(built / "My Title.iso"), "--launcher", str(TEMPLATE)))
check(isonator.is_launcher((built / "default.xbe").read_bytes()), "running again replaces its own launcher")
foreign = folder / "foreign"
foreign.mkdir()
(foreign / "Other.iso").write_bytes((built / "My Title.iso").read_bytes())
(foreign / "default.xbe").write_bytes(TITLE_XBE.read_bytes())
check(fails(lambda: isonator.run(arguments(str(foreign / "Other.iso"), "--launcher", str(TEMPLATE)))), "a title's own default.xbe is not replaced")
isonator.run(arguments(str(foreign / "Other.iso"), "--force", "--launcher", str(TEMPLATE)))
check(isonator.is_launcher((foreign / "default.xbe").read_bytes()), "--force replaces it")

# A split image: parts of at most PART_MAX bytes (made small here) that read as one.
isonator.PART_MAX = 16 * isonator.SECTOR
split = folder / "split"
isonator.run(arguments(str(source), "-o", str(split), "--split", "--name", "Split", "--launcher", str(TEMPLATE)))
parts = sorted(path.name for path in (split / "Split").iterdir())
check(parts == ["Split.1.iso", "Split.2.iso", "default.xbe"], f"a split image in two parts ({parts})")
joined = isonator.Image(str(split / "Split" / "Split.1.iso"))
check(joined.read_file("media/A.txt") == (source / "media" / "A.txt").read_bytes(), "a file across the parts reads back the same")
joined.close()

import shutil
shutil.rmtree(folder, ignore_errors=True)
print(f"isonator_host: done, {failures} failed", flush=True)
sys.exit(1 if failures else 0)
