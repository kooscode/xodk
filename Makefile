# XODK's own build: the SDK as it ships, in build/sdk/xodk (make/sdk.mk), all output under build/.
#     make                      the SDK: headers, libraries, host tools, the fragment and the samples
#     make fetch                download the pinned LLVM runtime sources (done by `make` when they are missing)
#     make samples              build every sample inside the SDK, exactly as a user would (and XODK Dash)
#     make dash                 XODK Dash, the console-side debug dashboard, built inside the SDK: tools/xodk_dash/xodk_dash.xbe,
#                               and its disc image, which the xemu tests boot from
#     make isonator             XODK isonator's launcher, built inside the SDK: tools/isonator/isonator_launcher.xbe
#     make dash_logo            XODK Dash's logo drawn into its PNG files (after a change to its SVG)
#     make canvas_fonts         the canvas's font tables made from the Modern DOS 8 x 8 and 8 x 16 fonts
#     make sdl_tests            SDL's test library and testautomation suites, for tests/sdl_testautomation
#     make host_tests           every test that runs on this machine (tests/*_host); HOST_TESTS="files_host ui_host" names
#                               some, HOST_TESTS_SKIP leaves some out
#     make package VERSION=X.Y.Z  build/sdk/xodk_vX.Y.Z_<host>.zip, the SDK to hand out
#     make clean                remove build/ except the downloads
# Titles do not use this file: they include the SDK's xodk.mk (in this tree, the xodk.mk beside this file, which runs it).

XODK := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
# The source tree, for make/toolchain.mk's XODK_PATH_MAP (also in the samples and XODK Dash built from here).
export XODK_SOURCE_ROOT := $(XODK)
XODK_BUILD := $(XODK)/build
BUILD := $(XODK_BUILD)
SOURCE_ROOT := $(XODK)

.DEFAULT_GOAL := all

# Each fragment adds its archives to XODK_ARCHIVES and its host tools to XODK_TOOLS.
XODK_ARCHIVES :=
XODK_TOOLS :=

include $(XODK)/make/sdk.mk
include $(XODK)/make/toolchain.mk
include $(XODK)/make/rules.mk
include $(XODK)/make/llvm_runtimes.mk

include $(XODK)/make/picolibc/picolibc.mk
include $(XODK)/make/compiler_rt.mk
include $(XODK)/src/runtime/runtime.mk
include $(XODK)/src/console/console.mk
include $(XODK)/src/title/title.mk
include $(XODK)/src/debug/debug.mk
include $(XODK)/src/profile/profile.mk
include $(XODK)/src/graphics/graphics.mk
include $(XODK)/src/input/input.mk
include $(XODK)/src/ui/ui.mk
include $(XODK)/src/crypto/crypto.mk
include $(XODK)/src/network/network.mk
include $(XODK)/src/online/online.mk
include $(XODK)/src/live/live.mk
include $(XODK)/src/audio/audio.mk
include $(XODK)/src/math/math.mk
include $(XODK)/src/media/media.mk
include $(XODK)/make/zlib/zlib.mk
include $(XODK)/make/libpng/libpng.mk
include $(XODK)/make/libjpeg/libjpeg.mk
# The standard engines on XODK's areas.
include $(XODK)/src/engines/opengl/opengl.mk
include $(XODK)/src/engines/sdl3/sdl3.mk
include $(XODK)/src/engines/sdl3/sdl3_image.mk
include $(XODK)/src/engines/sdl3/sdl3_ttf.mk
include $(XODK)/src/engines/sdl3/sdl3_mixer.mk
include $(XODK)/src/engines/sdl3/sdl3_net.mk
# SDL's conformance tests (not part of the SDK).
include $(XODK)/src/engines/sdl3/sdl3_test.mk
include $(XODK)/tools/tools.mk
include $(XODK)/tools/vscode_extension/vscode_extension.mk

# libc++'s headers are installed into include/stdlib (make/llvm_runtimes.mk) before the headers count as staged.
$(XODK_STAGED_HEADERS): | $(LIBCXX_HEADERS)
# The public headers each area's fragment listed.
$(XODK_STAGED_HEADERS): $(foreach header,$(XODK_PUBLIC_HEADERS),$(XODK)/$(firstword $(subst :, ,$(header))))

# libxodk.a: every archive but the standard libraries', merged member by member with an llvm-ar MRI script.
$(XODK_SDK)/lib/libxodk.a: $(filter-out $(XODK_STANDARD_ARCHIVES),$(XODK_ARCHIVES))
	@mkdir -p $(@D)
	@echo "[ AR   ] libxodk.a"
	$(QUIET)rm -f $@ && { echo 'CREATE $@'; for archive in $^; do echo "ADDLIB $$archive"; done; echo SAVE; echo END; } | $(ARCHIVER) -M

.PHONY: all sdk headers sdk_contents libraries tools samples dash isonator clean version_header
all: sdk isonator
# Two passes: the headers are staged first, so the objects that include a changed header see its new time in the
# second pass (make reads a file's time once per run, before the staging would have updated it).
sdk:
	$(QUIET)$(MAKE) --no-print-directory headers
	$(QUIET)$(MAKE) --no-print-directory sdk_contents
headers: $(XODK_STAGED_HEADERS)
	@:
sdk_contents: libraries tools $(XODK_SDK_ARCHIVES) $(XODK_STAGED_HEADERS) $(XODK_SDK_FILES) sdk_folders version_header
libraries: $(XODK_ARCHIVES)
tools: $(XODK_TOOLS)

# XODK Dash builds as a title against the SDK, like a sample; its XBE then ships in the SDK beside its source. It shows
# XODK's version: VERSION (make package VERSION=X.Y.Z), else git describe of this tree without the v, else dev.
XODK_VERSION := $(or $(VERSION),$(shell git -C $(XODK) describe --tags --match 'v[0-9]*' --dirty 2>/dev/null | sed 's/^v//'),dev)
# <xodk/version.h>: the SDK's version (XODK_VERSION below) for titles to print; written only when it changes, so that a
# build of the same version compiles nothing again. After the headers' staging, which empties include/xodk.
XODK_VERSION_HEADER := $(XODK_INCLUDE)/xodk/version.h
version_header: $(XODK_STAGED_HEADERS)
	$(QUIET)mkdir -p $(dir $(XODK_VERSION_HEADER))
	$(QUIET)printf '%s\n' '// SPDX-License-Identifier: MIT' '// SPDX-FileCopyrightText: 2026 XODK contributors' '' \
	    '// The XODK SDK this title was built with (generated by the SDK build).' '#pragma once' \
	    '#define XODK_SDK_VERSION "$(XODK_VERSION)"' '#ifdef __cplusplus' 'namespace xodk {' \
	    '// The XODK SDK this title was built with: a release ("0.1.14"), a development build ("0.1.14-7-gbe26ddd7"), or "dev".' \
	    'constexpr const char *GetVersion()' '{' '    return XODK_SDK_VERSION;' '}' '}  // namespace xodk' '#endif' \
	    > $(XODK_VERSION_HEADER).new
	$(QUIET)cmp -s $(XODK_VERSION_HEADER).new $(XODK_VERSION_HEADER) && rm $(XODK_VERSION_HEADER).new || mv $(XODK_VERSION_HEADER).new $(XODK_VERSION_HEADER)

# With its disc image: the xemu tests boot the dash from it, and one left from an earlier build would be the dash they test.
dash: sdk
	$(QUIET)$(MAKE) --no-print-directory -C $(XODK_SDK)/tools/xodk_dash XODK_DASH_VERSION=$(XODK_VERSION) all iso
	$(QUIET)cp -p $(XODK_SDK)/tools/xodk_dash/build/xbox/default.xbe $(XODK_SDK)/tools/xodk_dash/xodk_dash.xbe
	$(QUIET)printf '%s\n' '$(XODK_VERSION)' > $(XODK_SDK)/tools/xodk_dash/xodk_dash.version

isonator: sdk
	$(QUIET)$(MAKE) --no-print-directory -C $(XODK_SDK)/tools/isonator
	$(QUIET)cp -p $(XODK_SDK)/tools/isonator/build/xbox/default.xbe $(XODK_SDK)/tools/isonator/isonator_launcher.xbe

# XODK Dash's logo drawn into PNG files at both screen sizes (sdk/tools/xodk_dash/xodk_dash_logo_*.png, kept in git): the
# dash shows them without SDL_image. Run after changing xodk_dash_logo.svg.
SVG_TO_PNG := $(XODK_BUILD)/tools/svg_to_png
$(SVG_TO_PNG): $(XODK)/tools/svg_to_png/main.cpp
	@mkdir -p $(@D)
	@echo "[ HOST ] svg_to_png"
	$(QUIET)$(HOST_CXX) -std=c++23 -O2 -w -isystem $(XODK)/third_party/SDL_image/src -isystem $(XODK)/third_party/stb -o $@ $< -lm
# The canvas's fonts: the Modern DOS 8 x 8 and 8 x 16 TrueType files turned into tables of one-bit glyphs
# (src/graphics/canvas/modern_dos_*.inc, kept in git), so the canvas draws text without a font library.
BITMAP_FONT := $(XODK_BUILD)/tools/bitmap_font
$(BITMAP_FONT): $(XODK)/tools/bitmap_font/main.cpp
	@mkdir -p $(@D)
	@echo "[ HOST ] bitmap_font"
	$(QUIET)$(HOST_CXX) -std=c++23 -O2 -w -isystem $(XODK)/third_party/stb -o $@ $< -lm
# The SDK this tree builds (build/sdk/xodk), as a title's make print-sdk prints its SDK: the VS Code extension asks it
# when the open folder is this tree.
.PHONY: print-sdk
print-sdk:
	@echo $(XODK_SDK)

.PHONY: dash_logo
dash_logo: $(SVG_TO_PNG)
	$(QUIET)$(SVG_TO_PNG) $(XODK)/sdk/tools/xodk_dash/xodk_dash_logo.svg 640 104 $(XODK)/sdk/tools/xodk_dash/xodk_dash_logo_480.png
	$(QUIET)$(SVG_TO_PNG) $(XODK)/sdk/tools/xodk_dash/xodk_dash_logo.svg 960 156 $(XODK)/sdk/tools/xodk_dash/xodk_dash_logo_720.png

.PHONY: canvas_fonts
canvas_fonts: $(BITMAP_FONT)
	$(QUIET)$(BITMAP_FONT) $(XODK)/third_party/modern_dos/ModernDOS8x8.ttf 8 8 MODERN_DOS_8X8 $(XODK)/src/graphics/canvas/modern_dos_8x8.inc
	$(QUIET)$(BITMAP_FONT) $(XODK)/third_party/modern_dos/ModernDOS8x16.ttf 8 16 MODERN_DOS_8X16 $(XODK)/src/graphics/canvas/modern_dos_8x16.inc

samples: sdk dash isonator
	$(QUIET)for sample in $(sort $(dir $(wildcard $(XODK_SDK)/samples/*/*/Makefile))); do \
	    $(MAKE) --no-print-directory -C $$sample || exit 1; \
	done

# Before a release: every sample booted in an offscreen xemu on OXOS and photographed (build/sample_screenshots/index.html);
# a black screen fails. Needs OXOS beside XODK (or XODK_TEST_OXOS) and ffmpeg.
.PHONY: sample_screenshots
sample_screenshots: samples
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/sample_screenshots.py

# The host tests (tests/*_host): each builds and runs on this machine and fails when one of its checks fails. The C++
# ones compile with LLVM 21's clang as make/toolchain.mk found it (HOST_TEST_CXX and HOST_TEST_CC name another compiler).
# Every test runs; the ones that failed are named at the end. tests/isonator is the title isonator_host reads.
# The SDK's sources lean on picolibc on the console; tests/common/host_c_library stands in for what a host's C library
# lacks of it: <threads.h> on macOS and MinGW (searched after the system's own), a few POSIX calls on Windows.
# Some of the sources hold x86 instructions (the memory functions, the profiler's time stamp, the video decoder's SSE),
# so on an Apple Silicon Mac the tests are built for x86-64 and run under Rosetta.
HOST_TESTS ?= $(filter-out $(HOST_TESTS_SKIP),$(sort $(notdir $(wildcard $(XODK)/tests/*_host))))
HOST_TEST_CXX ?= $(XODK_LLVM)/bin/clang++
HOST_TEST_CC ?= $(XODK_LLVM)/bin/clang
HOST_TEST_FLAGS := -idirafter $(XODK)/tests/common/host_c_library \
    $(if $(filter windows,$(XODK_HOST)),-include $(XODK)/tests/common/host_c_library/posix_on_windows.h) \
    $(if $(filter darwin_arm64,$(XODK_HOST)_$(shell uname -m)),-arch x86_64)
.PHONY: host_tests
host_tests: isonator
	$(QUIET)$(MAKE) --no-print-directory -C $(XODK)/tests/isonator
	$(QUIET)failed=; for test in $(HOST_TESTS); do \
	    echo "[ TEST ] $$test"; \
	    $(MAKE) --no-print-directory -C $(XODK)/tests/$$test XODK_LLVM='$(XODK_LLVM)' XODK_PYTHON='$(XODK_PYTHON)' HOST_CXX='$(HOST_TEST_CXX) $(HOST_TEST_FLAGS)' \
	        HOST_CC='$(HOST_TEST_CC) $(HOST_TEST_FLAGS)' \
	        || failed="$$failed $$test"; \
	done; \
	if [ -n "$$failed" ]; then echo "host_tests: failed:$$failed" >&2; exit 1; fi; \
	echo "host_tests: all passed"

clean:
	rm -rf $(XODK_BUILD)/objects $(XODK_BUILD)/generated $(XODK_BUILD)/sdk $(XODK_BUILD)/libraries $(XODK_BUILD)/tools $(XODK_BUILD)/bin $(XODK_BUILD)/llvm/include
