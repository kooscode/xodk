# XODK's own build: the SDK as it ships, in build/sdk/xodk (make/sdk.mk), all output under build/.
#     make                      the SDK: headers, libraries, host tools, the fragment and the samples
#     make fetch                download the pinned LLVM runtime sources (done by `make` when they are missing)
#     make samples              build every sample inside the SDK, exactly as a user would (and XODK Dash)
#     make dash                 XODK Dash, the console-side debug dashboard, built inside the SDK: tools/xodk_dash/xodk_dash.xbe
#     make isonator             XODK isonator's launcher, built inside the SDK: tools/isonator/isonator_launcher.xbe
#     make dash_logo            XODK Dash's logo drawn into its PNG files (after a change to its SVG)
#     make canvas_fonts         the canvas's font tables made from the Modern DOS 8 x 8 and 8 x 16 fonts
#     make sdl_tests            SDL's test library and testautomation suites, for tests/sdl_testautomation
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
include $(XODK)/src/graphics/graphics.mk
include $(XODK)/src/input/input.mk
include $(XODK)/src/ui/ui.mk
include $(XODK)/src/crypto/crypto.mk
include $(XODK)/src/network/network.mk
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

.PHONY: all sdk headers sdk_contents libraries tools samples dash isonator clean
all: sdk isonator
# Two passes: the headers are staged first, so the objects that include a changed header see its new time in the
# second pass (make reads a file's time once per run, before the staging would have updated it).
sdk:
	$(QUIET)$(MAKE) --no-print-directory headers
	$(QUIET)$(MAKE) --no-print-directory sdk_contents
headers: $(XODK_STAGED_HEADERS)
	@:
sdk_contents: libraries tools $(XODK_SDK_ARCHIVES) $(XODK_STAGED_HEADERS) $(XODK_SDK_FILES) sdk_folders
libraries: $(XODK_ARCHIVES)
tools: $(XODK_TOOLS)

# XODK Dash builds as a title against the SDK, like a sample; its XBE then ships in the SDK beside its source. It shows
# XODK's version: VERSION (make package VERSION=X.Y.Z), else git describe of this tree without the v, else dev.
XODK_VERSION := $(or $(VERSION),$(shell git -C $(XODK) describe --tags --match 'v[0-9]*' --dirty 2>/dev/null | sed 's/^v//'),dev)
dash: sdk
	$(QUIET)$(MAKE) --no-print-directory -C $(XODK_SDK)/tools/xodk_dash XODK_DASH_VERSION=$(XODK_VERSION)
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

# Before a release: every sample booted in an xemu window on OXOS and photographed (build/sample_screenshots/index.html);
# a black screen fails. Needs OXOS beside XODK (or XODK_TEST_OXOS) and ffmpeg.
.PHONY: sample_screenshots
sample_screenshots: samples
	$(QUIET)python3 -I $(XODK)/tools/sample_screenshots.py

clean:
	rm -rf $(XODK_BUILD)/objects $(XODK_BUILD)/generated $(XODK_BUILD)/sdk $(XODK_BUILD)/libraries $(XODK_BUILD)/tools $(XODK_BUILD)/bin $(XODK_BUILD)/llvm/include
