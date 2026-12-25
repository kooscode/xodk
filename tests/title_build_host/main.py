#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# SPDX-FileCopyrightText: 2026 XODK contributors
"""A title's objects are compiled again when a header they include changes, wherever their sources are.

The SDK's own xodk.mk and make/rules.mk build a title in a folder made here, with the host's clang standing in for LLVM 21
(a stub make/toolchain.mk; nothing is linked). The title names a source beside its Makefile, one in the folder above
(../common/near.cpp, whose object lands in build/bin/common/) and one two folders above (../../shared/far.cpp, whose
object lands in build/shared/, outside build/bin/): a header change must rebuild the objects that include it, and only
those, in all three places (github.com/kooscode/xodk/issues/10). A title is also built again whole when the SDK it
names changes its version or its folder, whatever the dates of the SDK's files, and the record of what goes into its
XBE changes with the title's version."""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[2]
failures = 0


def check(condition, what):
    global failures
    print(f"title_build_host: {'PASS' if condition else 'FAIL'} {what}", flush=True)
    failures += 0 if condition else 1


for compiler in ("clang", "clang++"):
    if shutil.which(compiler) is None:
        sys.exit(f"title_build_host: {compiler} is missing (the host's clang compiles the title here)")

folder = pathlib.Path(tempfile.mkdtemp(prefix="title_build_host_"))
# The SDK as it ships, as far as a title's objects need it: xodk.mk and rules.mk as they are, the toolchain stubbed, and
# empty stand-ins for what xodk.mk checks is there.
sdk = folder / "sdk"
(sdk / "make").mkdir(parents=True)
shutil.copy(TREE / "sdk" / "xodk.mk", sdk / "xodk.mk")
shutil.copy(TREE / "make" / "rules.mk", sdk / "make" / "rules.mk")
(sdk / "make" / "toolchain.mk").write_text(
    "CC := clang\nCXX := clang++\nNM := llvm-nm\nOBJCOPY := llvm-objcopy\nREADOBJ := llvm-readobj\nLINKER := false\n"
    "ARCHIVER := false\nXODK_CFLAGS = -std=gnu17\nXODK_CXXFLAGS = -std=c++17\nXODK_ASFLAGS =\n")
(sdk / "include" / "xodk").mkdir(parents=True)
(sdk / "lib").mkdir()
for library in ("libxodk.a", "libc++.a", "libc++abi.a", "libunwind.a", "libc.a", "libclang_rt.builtins.a"):
    (sdk / "lib" / library).write_bytes(b"!<arch>\n")
(sdk / "bin").mkdir()
(sdk / "bin" / "cxbe").write_text("")

# The title and the code it shares with others.
title = folder / "titles" / "one"
title.mkdir(parents=True)
(folder / "titles" / "common").mkdir()
(folder / "shared").mkdir()
(title / "own.hpp").write_text("struct Own { virtual int Value(); };\n")
(title / "main.cpp").write_text('#include "own.hpp"\nint Own::Value() { return 1; }\nint main() { return 0; }\n')
(folder / "titles" / "common" / "near.hpp").write_text("struct Near { virtual int Value(); };\n")
(folder / "titles" / "common" / "near.cpp").write_text('#include "near.hpp"\nint Near::Value() { return 2; }\n')
(folder / "shared" / "far.hpp").write_text("struct Far { virtual int Value(); };\n")
(folder / "shared" / "far.cpp").write_text('#include "far.hpp"\nint Far::Value() { return 3; }\n')
(title / "Makefile").write_text(
    "XODK_TITLE := One\nXODK_SOURCES := main.cpp ../common/near.cpp ../../shared/far.cpp\n"
    f"include {sdk}/xodk.mk\n"
    ".PHONY: objects\nobjects: $(TITLE_OBJECTS)\n")

objects = {
    "main.cpp": title / "build" / "bin" / "objects" / "main.cpp.o",
    "../common/near.cpp": title / "build" / "bin" / "common" / "near.cpp.o",
    "../../shared/far.cpp": title / "build" / "shared" / "far.cpp.o",
}
headers = {
    "main.cpp": title / "own.hpp",
    "../common/near.cpp": folder / "titles" / "common" / "near.hpp",
    "../../shared/far.cpp": folder / "shared" / "far.hpp",
}
environment = {name: value for name, value in os.environ.items() if not name.startswith("XODK_") and name not in ("BUILD", "MAKEFLAGS")}


def make(*arguments):
    return subprocess.run(["make", "--no-print-directory", "-C", str(title), *arguments], capture_output=True, text=True,
                          timeout=60, env=environment)


def times():
    return {source: path.stat().st_mtime_ns if path.exists() else None for source, path in objects.items()}


# Every source, header and SDK file dates from long ago, so each step below can say exactly which file is newer than
# which object without waiting for the clock.
start = __import__("time").time()
for path in folder.rglob("*"):
    os.utime(path, (start - 1000, start - 1000))


def age(path, seconds_ago):
    os.utime(path, (start - seconds_ago, start - seconds_ago))


built = make("objects")
check(built.returncode == 0 and all(path.exists() for path in objects.values()),
      f"the title's three objects are built where xodk_objects puts them ({built.stderr.strip()[-300:]})")
check(all(path.with_suffix(".d").exists() for path in objects.values()), "each object has its dependency file beside it")
check(make("-q", "objects").returncode == 0, "nothing is out of date right after the build")
# The record of which SDK built the title dates from before the objects too, as in a title built a while ago.
identity = title / "build" / "bin" / "sdk_identity"
check(identity.exists(), "the build records which SDK it used")
age(identity, 600)

# Each header in turn, changed after every object was built: only the object of the source that includes it is compiled
# again.
for source, header in headers.items():
    for path in objects.values():
        age(path, 500)
        age(path.with_suffix(".d"), 500)
    header.write_text(header.read_text().replace("{ virtual", "{ virtual void Added(); virtual"))
    age(header, 100)
    before = times()
    remade = make("objects")
    after = times()
    rebuilt = sorted(name for name in objects if after[name] != before[name])
    check(remade.returncode == 0 and rebuilt == [source],
          f"a change to {header.name} rebuilds {source}'s object and no other (rebuilt: {rebuilt})")
    check(make("-q", "objects").returncode == 0, f"after {header.name}'s change is built, nothing is out of date")
    age(header, 1000)

# A header the far source no longer includes can go: its dependency file names it, but only as a target with nothing to
# make (-MP), so the build goes on.
far_source = folder / "shared" / "far.cpp"
far_source.write_text("struct Far { virtual int Value(); };\nint Far::Value() { return 3; }\n")
headers["../../shared/far.cpp"].unlink()
gone = make("objects")
check(gone.returncode == 0 and objects["../../shared/far.cpp"].stat().st_mtime > start - 100,
      f"a header removed from the far source is no longer needed ({gone.stderr.strip()[-300:]})")
headers["../../shared/far.cpp"].write_text("struct Far { virtual int Value(); };\n")
far_source.write_text('#include "far.hpp"\nint Far::Value() { return 3; }\n')
age(headers["../../shared/far.cpp"], 1000)
age(far_source, 1000)

# A newer SDK release in the same folder: its files carry the release's fixed date, older than every object, so only
# its version says that the title must be built again.
version_header = sdk / "include" / "xodk" / "version.h"
version_header.write_text('#define XODK_SDK_VERSION "1.0.0"\n')
age(version_header, 1000)
first_release = make("objects")
check(first_release.returncode == 0 and make("-q", "objects").returncode == 0, "the title is built with the SDK's first release")
for path in objects.values():
    age(path, 500)
    age(path.with_suffix(".d"), 500)
age(identity, 600)
before = times()
check(make("-q", "objects").returncode == 0 and times() == before, "a make with the same SDK builds nothing")
version_header.write_text('#define XODK_SDK_VERSION "1.0.1"\n')
age(version_header, 1000)
remade = make("objects")
after = times()
check(remade.returncode == 0 and all(after[name] != before[name] for name in objects),
      "a new SDK version with old file times rebuilds every object")
check(make("-q", "objects").returncode == 0, "after the new SDK version is built, nothing is out of date")

# The same title pointed at an SDK in another folder is built again too.
other_sdk = folder / "other_sdk"
shutil.copytree(sdk, other_sdk)
for path in [other_sdk, *other_sdk.rglob("*")]:
    age(path, 1000)
(title / "Makefile").write_text((title / "Makefile").read_text().replace(f"{sdk}/xodk.mk", f"{other_sdk}/xodk.mk"))
age(title / "Makefile", 1000)
for path in objects.values():
    age(path, 500)
    age(path.with_suffix(".d"), 500)
before = times()
moved = make("objects")
after = times()
check(moved.returncode == 0 and all(after[name] != before[name] for name in objects),
      "an SDK in another folder rebuilds every object")

# The debug build (build/debug/bin) follows the same rules.
debug = make("XODK_DEBUG=yes", "objects")
debug_far = title / "build" / "debug" / "shared" / "far.cpp.o"
check(debug.returncode == 0 and debug_far.exists(), "a debug build puts the far source's object in build/debug/shared/")
for path in debug_far.parent.parent.rglob("*.o"):
    age(path, 500)
age(title / "build" / "debug" / "bin" / "sdk_identity", 600)
check(make("XODK_DEBUG=yes", "-q", "objects").returncode == 0, "the debug build is up to date before the header changes")
age(headers["../../shared/far.cpp"], 100)
check(make("XODK_DEBUG=yes", "-q", "objects").returncode == 1, "the debug build sees far.hpp's change too")

# What cxbe writes into the XBE besides the image is recorded, and the record changes with the title's version, so
# that a new XODK_TITLE_VERSION alone builds the XBE again.
settings = title / "build" / "bin" / "xbe_settings"
check(settings.exists() and settings.read_text().splitlines()[-1] == "", "the XBE's settings record a title without a version")
age(settings, 500)
first_time = settings.stat().st_mtime_ns
make("XODK_TITLE_VERSION=3", "objects")
check(settings.read_text().splitlines()[-1] == "3" and settings.stat().st_mtime_ns != first_time, "a title version changes the record")
age(settings, 500)
first_time = settings.stat().st_mtime_ns
make("XODK_TITLE_VERSION=3", "objects")
check(settings.stat().st_mtime_ns == first_time, "the same version again leaves the record as it is")
make("XODK_TITLE_VERSION=0x00010002", "objects")
check(settings.read_text().splitlines()[-1] == "0x00010002" and settings.stat().st_mtime_ns != first_time, "another version changes it again")

shutil.rmtree(folder)
print(f"title_build_host: done, {failures} failed", flush=True)
sys.exit(1 if failures else 0)
