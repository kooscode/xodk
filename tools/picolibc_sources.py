#!/usr/bin/env python3
# Writes make/picolibc/sources.mk: the picolibc source files XODK builds with plain make. It reads the file lists from
# picolibc's own meson.build files as text (third_party/picolibc; no build tool runs), so the list follows upstream.
# Run it after moving the picolibc submodule pin.
#
# Each picolibc source folder lists its files in arrays and hands them to a `foreach file : ARRAY` loop. This script
# evaluates the array assignments and the few `if OPTION` blocks around them with XODK's settings, and takes the
# arrays those loops walk. A condition it does not know stops it, so a new upstream option is always a decision.

import pathlib
import re
import sys

REPOSITORY = pathlib.Path(__file__).resolve().parent.parent
PICOLIBC = REPOSITORY / "third_party" / "picolibc"
OUTPUT = REPOSITORY / "make" / "picolibc" / "sources.mk"

# The folders picolibc builds into libc and libm (picolibc's libc/meson.build and libm/meson.build), without the machine
# folders: XODK's x86 memory functions replace picolibc's, and the rest of libc/machine/x86 is bare-metal start-up code.
FOLDERS = [
    "libc/argz", "libc/ctype", "libc/errno", "libc/iconv", "libc/locale", "libc/misc", "libc/posix", "libc/search",
    "libc/signal", "libc/ssp", "libc/stdio", "libc/stdlib", "libc/string", "libc/time", "libc/xdr", "libc/uchar",
    "libc/ubsan", "libm/math", "libm/common", "libm/fenv", "libm/ld", "libm/complex",
]

# XODK's answers to the options the lists depend on.
CONDITIONS = {
    "use_stdlib": False,          # picolibc's libc/native: only for hosted test builds
    "posix_console": False,       # XODK's C runtime provides stdin, stdout and stderr itself
    "io_float_exact": True,       # correctly rounded float conversion (Ryu)
    "enable_malloc": False,       # XODK keeps dlmalloc (src/runtime/memory)
    "have_complex": True,
    "fast_strcmp": True,
    "srcs_strcmp_use != []": True, # picolibc builds the strcmp family as its own library when there is one
}

# Files XODK replaces with its own (src/runtime/c): the measured memcpy, memmove and memset, the placeholder locks of
# single-threaded bare-metal builds, and stdio's open modes (files.cpp's __stdio_flags adds C11's exclusive "x").
REPLACED = {"libc/string/memcpy.c", "libc/string/memmove.c", "libc/string/memset.c", "libc/string/memcmp.c", "libc/misc/lock.c", "libc/stdio/sflags.c"}


def ReadStatements(text):
    """Yields the meson statements of a file, an array literal spanning several lines joined into one."""
    pending = ""
    for line in text.splitlines():
        line = line.split("#", 1)[0].rstrip()
        if not line.strip():
            continue
        pending = f"{pending} {line.strip()}" if pending else line.strip()
        if pending.count("[") == pending.count("]") and pending.count("(") == pending.count(")"):
            yield pending
            pending = ""
    if pending:
        raise SystemExit(f"picolibc_sources.py: unterminated statement: {pending[:80]}")


def Evaluate(expression, arrays):
    expression = expression.strip()
    if expression.startswith("["):
        return re.findall(r"'([^']*)'", expression)
    if expression.startswith("'"):
        return [expression.strip("'")]
    result = []
    for name in expression.split("+"):
        name = name.strip()
        if name not in arrays:
            raise SystemExit(f"picolibc_sources.py: unknown array {name}")
        result += arrays[name]
    return result


def Condition(text):
    text = text.strip()
    if text not in CONDITIONS:
        raise SystemExit(f"picolibc_sources.py: unknown condition `{text}`; add XODK's answer to CONDITIONS")
    return CONDITIONS[text]


def ReadFolder(folder):
    """Returns the sources of one folder, and those that picolibc builds with -O3."""
    arrays = {}
    walked = []
    active = [True]
    loopDepth = 0
    for statement in ReadStatements((PICOLIBC / folder / "meson.build").read_text()):
        word = statement.split()[0]
        if word == "foreach":
            match = re.fullmatch(r"foreach file : (\w+)", statement)
            if match and loopDepth == 0 and active[-1]:
                walked.append(match.group(1))
            loopDepth += 1
            continue
        if word == "endforeach":
            loopDepth -= 1
            continue
        if loopDepth:
            continue
        if word == "if":
            active.append(active[-1] and Condition(statement[2:]))
        elif word == "else":
            active[-1] = active[-2] and not active[-1]
        elif word == "elif":
            raise SystemExit(f"picolibc_sources.py: elif outside a loop in {folder}")
        elif word == "endif":
            active.pop()
        elif not active[-1]:
            continue
        else:
            match = re.fullmatch(r"(\w+)\s*(\+?=)\s*(.*)", statement)
            if match and (match.group(3).startswith(("[", "'")) or re.fullmatch(r"[\w\s+]+", match.group(3))):
                values = Evaluate(match.group(3), arrays)
                name = match.group(1)
                arrays[name] = arrays.get(name, []) + values if match.group(2) == "+=" else values
    if not walked:
        walked = ["srcs_" + folder.rsplit("/", 1)[1]]
    sources = []
    fast = []
    for name in walked:
        for file in arrays[name]:
            path = f"{folder}/{file}"
            (fast if name == "srcs_strcmp" else sources).append(path)
    return sources, fast


def MakeList(variable, files):
    lines = [f"{variable} := \\"]
    lines += [f"    {file} \\" for file in files]
    lines.append("")
    return lines


def Main():
    sources = []
    fast = []
    for folder in FOLDERS:
        if folder == "libm/complex" and not CONDITIONS["have_complex"]:
            continue
        folderSources, folderFast = ReadFolder(folder)
        sources += folderSources
        fast += folderFast
    # The x87/SSE floating-point environment is the one machine file XODK takes from picolibc; it replaces the generic
    # libm/fenv/fenv.c, as picolibc's own build does.
    sources.append("libm/machine/x86/fenv.c")
    sources.remove("libm/fenv/fenv.c")
    # And setjmp/longjmp, which only the machine folders have.
    sources.append("libc/machine/x86/setjmp.S")
    sources = sorted(set(sources) - REPLACED)
    fast = sorted(set(fast) - REPLACED)
    missing = [file for file in sources + fast if not (PICOLIBC / file).exists()]
    if missing:
        raise SystemExit("picolibc_sources.py: listed but missing: " + " ".join(missing))
    lines = ["# Generated by tools/picolibc_sources.py from third_party/picolibc's meson.build lists. Do not edit; regenerate.", ""]
    lines += ["# Built with XODK's C runtime flags."]
    lines += MakeList("PICOLIBC_SOURCES", sources)
    lines += ["# Built with -O3 as well, as picolibc does (its fast-strcmp option)."]
    lines += MakeList("PICOLIBC_FAST_SOURCES", fast)
    OUTPUT.parent.mkdir(parents=True, exist_ok=True)
    OUTPUT.write_text("\n".join(lines))
    print(f"{OUTPUT.relative_to(REPOSITORY)}: {len(sources)} + {len(fast)} files")
    return 0


if __name__ == "__main__":
    sys.exit(Main())
