# The SDK as it ships. build/sdk/ is the package, zipped as it is by `make package`:
#
#     build/sdk/
#         README.md          what each folder is, building Hello World, installing the VS Code extension (package/README.md)
#         LICENSE            XODK's licence (MIT) and its copyright holders
#         xodk/              the SDK (below)
#         vscode_extension/  xodk.vsix, XODK's VS Code extension (make vscode_extension)
#         hello_world/       the smallest title, built against ../xodk (package/hello_world)
#
# build/sdk/xodk/ holds everything a title needs
# and nothing it does not. A user unzips it, includes xodk.mk and never builds XODK's source. XODK's own build stages the
# headers before compiling anything, so its libraries are built against the very headers that ship.
#
#     build/sdk/xodk/
#         xodk.mk  README.md  PERFORMANCE.md  AGENTS.md (the guide for coding agents; CLAUDE.md imports it)  agents/  LICENSE  THIRD_PARTY.md  docs/ (the topic pages, cpp_style.md)
#         LICENSES/  the licence texts; third_party/ each component's own licence and copyright notice
#         source/    cxbe's source (GPL-2.0-or-later), which ships beside its binary in bin/
#         make/      toolchain.mk, rules.mk (included by xodk.mk), print_flags.mk (for bin/xodk-cc and friends)
#         include/   what a title reads: <xodk.hpp>, <xodk.h>, <xodk/...>, and the standard engines <SDL3/...> (SDL with
#                    SDL_image, SDL_ttf, SDL_mixer and SDL_net), <GLES/...>; the bundled libraries' <zlib.h>, <png.h>,
#                    <jpeglib.h> and FreeType's <ft2build.h> with <freetype/...>;
#                    stdlib/ holds the C and C++ standard libraries' headers (XODK's additions, the socket headers
#                    <sys/socket.h>, <netdb.h>, <winsock2.h>, ...; c/ picolibc, c++/v1 libc++)
#         lib/       libxodk.a: XODK with SDL3, GLES and the third-party code XODK uses inside; the standard libraries
#         bin/       cxbe, extract-xiso, vertex_program_assembler, the kernel import check, compiler wrappers,
#                    xodk (deploying to a console, xemu for debugging, the VS Code files)
#         share/     read-only data titles put on their discs: certificates/mozilla_ca_bundle.pem (MPL-2.0, from
#                    third_party/ca_certificates; xodk.mk's XODK_CA_BUNDLE = yes copies it) and fonts/vegur_regular.otf,
#                    vegur_bold.otf and vegur_light.otf (CC0-1.0, from third_party/vegur), a font family for titles' text;
#                    XODK Dash builds the regular cut in
#         vscode/    the VS Code files `make vscode` copies into a title's .vscode/ (launch, tasks and settings for debugging)
#         samples/   the samples by section (basics/, system/, graphics_opengl/, ...), each built with make in its folder
#         tools/     the console-side tools, built like the samples: xodk_dash/ (XODK Dash, the debug dashboard), with its
#                    XBE prebuilt as tools/xodk_dash/xodk_dash.xbe (make dash), and isonator/ (the launcher `xodk isonator`
#                    puts beside disc images) prebuilt as tools/isonator/isonator_launcher.xbe (make isonator)

XODK_PACKAGE := $(XODK_BUILD)/sdk
XODK_SDK := $(XODK_PACKAGE)/xodk
XODK_INCLUDE := $(XODK_SDK)/include
XODK_STDLIB_INCLUDE := $(XODK_INCLUDE)/stdlib
XODK_HOST_TOOLS := $(XODK_SDK)/bin
# Each library is built on its own here, then the SDK's archives are made from them (below).
LIBRARIES := $(XODK_BUILD)/libraries

# What XODK's own libraries see beyond what titles see: XODK's private headers, named from src with their folder
# ("runtime/kernel/kernel.h", beside the code they declare), the Win32 subset (standard names, src/runtime/win32/include),
# and the public headers of the third-party code inside libxodk.a.
XODK_PRIVATE_INCLUDES := \
    -I$(XODK)/src \
    -isystem $(XODK)/src/runtime/win32/include \
    -isystem $(XODK)/src/network/lwip_port/include \
    -isystem $(XODK)/third_party/lwip/src/include \
    -isystem $(XODK)/third_party/cglm/include \
    -isystem $(XODK)/third_party/zlib \
    -isystem $(XODK)/third_party/libpng \
    -isystem $(XODK)/make/libpng \
    -isystem $(XODK)/third_party/libjpeg-turbo \
    -isystem $(XODK)/make/libjpeg

# tools/stage_files.py merges folders into the SDK: it copies only what changed and keeps the sources' times, so staging
# again rebuilds nothing, and SYNC also removes what the source no longer has. (XODK_PYTHON: make/toolchain.mk.)
SYNC = $(XODK_PYTHON) -I $(XODK)/tools/stage_files.py --delete
STAGE = $(XODK_PYTHON) -I $(XODK)/tools/stage_files.py --exclude CMakeLists.txt --exclude meson.build --exclude '*.in' --exclude module.modulemap

# --- Headers

XODK_STAGED_HEADERS := $(XODK_SDK)/.xodk_staged_headers
# The public headers sit beside their code in src/<area> (XODK_PUBLIC_HEADERS, "source:path in include/", set by each
# area's fragment); the umbrella headers in sdk/include; the standard engines' headers in their include folders.
XODK_PUBLIC_HEADERS :=
XODK_HEADER_SOURCES := $(shell find $(XODK)/sdk/include $(XODK)/src/engines/opengl/include $(XODK)/src/runtime/c/include $(XODK)/src/network/include \
    $(XODK)/make/picolibc/picolibc.h \
    $(XODK)/src/engines/sdl3/include -name '*.h*' 2>/dev/null) $(wildcard $(XODK)/third_party/SDL_mixer/include/SDL3_mixer/*.h $(XODK)/third_party/SDL_net/include/SDL3_net/*.h)
# The bundled libraries inside libxodk.a that titles use as they are (sdk/docs/porting.md "Bundled libraries"): their public
# headers as the libraries were built with them. zconf.h says unistd.h is there, as zlib's build does (z_off_t is off_t).
XODK_BUNDLED_HEADERS := $(addprefix $(XODK)/,third_party/zlib/zlib.h third_party/libpng/png.h third_party/libpng/pngconf.h make/libpng/pnglibconf.h \
    third_party/libjpeg-turbo/jpeglib.h third_party/libjpeg-turbo/jmorecfg.h third_party/libjpeg-turbo/jerror.h make/libjpeg/jconfig.h)
# picolibc's libc.a is built with its x86 machine/fenv.h (picolibc.mk puts libc/machine/x86 first), so titles get that one, not the generic
# stub whose fenv_t is an int and whose fe* functions do nothing.
XODK_FENV_HEADER := $(XODK)/third_party/picolibc/libc/machine/x86/machine/fenv.h
XODK_HEADER_SOURCES += $(XODK_FENV_HEADER) $(XODK_BUNDLED_HEADERS) $(XODK)/third_party/zlib/zconf.h
# FreeType's public headers as SDL_ttf's FreeType is built (its own configuration, unchanged); internal/ is FreeType's own.
XODK_HEADER_SOURCES += $(shell find $(XODK)/third_party/freetype/include -name '*.h' -not -path '*/internal/*')

$(XODK_STAGED_HEADERS): $(XODK_HEADER_SOURCES) $(XODK)/make/sdk.mk
	@echo "[ HDR  ] SDK headers"
	$(QUIET)mkdir -p $(XODK_INCLUDE) $(XODK_STDLIB_INCLUDE)/c
	$(QUIET)rm -rf $(XODK_INCLUDE)/xodk
	$(QUIET)$(STAGE) $(XODK)/sdk/include/ $(XODK)/src/engines/opengl/include/ $(XODK_INCLUDE)/
	$(QUIET)$(foreach header,$(XODK_PUBLIC_HEADERS),mkdir -p $(dir $(XODK_INCLUDE)/$(lastword $(subst :, ,$(header)))) \
	    && cp -p $(XODK)/$(firstword $(subst :, ,$(header))) $(XODK_INCLUDE)/$(lastword $(subst :, ,$(header))) &&) true
	$(QUIET)rm -rf $(XODK_INCLUDE)/SDL3_image $(XODK_INCLUDE)/SDL3_ttf $(XODK_INCLUDE)/SDL3_mixer $(XODK_INCLUDE)/SDL3_net
	$(QUIET)$(STAGE) --exclude SDL_platform_defines.h --exclude SDL_opengl.h $(XODK)/third_party/SDL/include/SDL3 $(XODK_INCLUDE)/SDL3
	$(QUIET)$(STAGE) $(XODK)/src/engines/sdl3/include/SDL3 $(XODK_INCLUDE)/SDL3
	$(QUIET)$(STAGE) $(XODK)/third_party/SDL_image/include/SDL3_image/ $(XODK)/third_party/SDL_ttf/include/SDL3_ttf/ \
	    $(XODK)/third_party/SDL_mixer/include/SDL3_mixer/ $(XODK)/third_party/SDL_net/include/SDL3_net/ $(XODK_INCLUDE)/SDL3/
	$(QUIET)for header in SDL_image.h SDL_ttf.h SDL_textengine.h SDL_mixer.h SDL_net.h; do \
	    sed 's|<SDL3_image/|<SDL3/|g; s|<SDL3_ttf/|<SDL3/|g; s|<SDL3_mixer/|<SDL3/|g; s|<SDL3_net/|<SDL3/|g' \
	        $(XODK_INCLUDE)/SDL3/$$header > $(XODK_INCLUDE)/SDL3/$$header.new \
	        && mv -f $(XODK_INCLUDE)/SDL3/$$header.new $(XODK_INCLUDE)/SDL3/$$header || exit 1; \
	done
	$(QUIET)$(STAGE) $(XODK)/src/runtime/c/include/ $(XODK)/src/network/include/ $(XODK_STDLIB_INCLUDE)/
	$(QUIET)$(STAGE) $(XODK)/make/picolibc/picolibc.h $(XODK)/third_party/picolibc/libc/include/ $(XODK_STDLIB_INCLUDE)/c/
	$(QUIET)cp -p $(XODK_FENV_HEADER) $(XODK_STDLIB_INCLUDE)/c/machine/fenv.h
	$(QUIET)cp -p $(XODK_BUNDLED_HEADERS) $(XODK_INCLUDE)/
	$(QUIET)rm -rf $(XODK_INCLUDE)/freetype
	$(QUIET)$(STAGE) --exclude internal $(XODK)/third_party/freetype/include/ $(XODK_INCLUDE)/
	$(QUIET)sed 's|^#ifdef HAVE_UNISTD_H .*|#if 1    /* XODK: zlib is built with HAVE_UNISTD_H */|' $(XODK)/third_party/zlib/zconf.h >$(XODK_INCLUDE)/zconf.h
	$(QUIET)touch $@

# --- The archives

# The C and C++ standard libraries ship as they are, beside it in lib/; everything else becomes the one libxodk.a. llvm-ar
# merges the archives member by member (an MRI script), the kernel's import library included.
XODK_STANDARD_ARCHIVES := $(addprefix $(LIBRARIES)/,libc.a libc++.a libc++abi.a libunwind.a libclang_rt.builtins.a)
XODK_SDK_ARCHIVES := $(XODK_SDK)/lib/libxodk.a $(patsubst $(LIBRARIES)/%,$(XODK_SDK)/lib/%,$(XODK_STANDARD_ARCHIVES))

# (The rule for libxodk.a is in the Makefile, after every fragment has added its archive to XODK_ARCHIVES.)
$(XODK_SDK)/lib/%.a: $(LIBRARIES)/%.a
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@

# --- The fragment, the documents and the samples

XODK_SDK_DOCS := $(patsubst $(XODK)/sdk/%,$(XODK_SDK)/%,$(wildcard $(XODK)/sdk/docs/*.md $(XODK)/sdk/docs/profiler/*.md $(XODK)/sdk/docs/profiler/reference/*.md))
# XODK's code style (docs/cpp_style.md), which the SDK's code and samples follow and the agent guide asks titles to follow.
XODK_SDK_STYLE_GUIDE := $(XODK_SDK)/docs/cpp_style.md
XODK_SDK_AGENT_DOCS := $(XODK_SDK)/AGENTS.md $(XODK_SDK)/agents/optimize.md $(XODK_SDK)/agents/findings.md $(XODK_SDK)/agents/measurable_title.md \
    $(XODK_SDK)/agents/build_a_title.md $(XODK_SDK)/agents/drive_a_console.md $(XODK_SDK)/agents/ui.md $(XODK_SDK)/agents/live.md
XODK_SDK_FILES := \
    $(XODK_SDK)/xodk.mk \
    $(XODK_SDK)/README.md \
    $(XODK_SDK)/PERFORMANCE.md \
    $(XODK_SDK)/CLAUDE.md \
    $(XODK_SDK_AGENT_DOCS) \
    $(XODK_SDK_DOCS) \
    $(XODK_SDK_STYLE_GUIDE) \
    $(XODK_SDK)/THIRD_PARTY.md \
    $(XODK_SDK)/make/toolchain.mk \
    $(XODK_SDK)/make/rules.mk \
    $(XODK_SDK)/make/print_flags.mk \
    $(XODK_HOST_TOOLS)/check_kernel_imports.py \
    $(XODK_HOST_TOOLS)/compact_unwind_tables.py \
    $(XODK_HOST_TOOLS)/xodk \
    $(addprefix $(XODK_HOST_TOOLS)/,xodk-cc xodk-c++ xodk-link xodk-ar)

$(XODK_SDK)/xodk.mk $(XODK_SDK)/README.md $(XODK_SDK)/PERFORMANCE.md $(XODK_SDK)/CLAUDE.md $(XODK_SDK_AGENT_DOCS) $(XODK_SDK_DOCS): $(XODK_SDK)/%: $(XODK)/sdk/%
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_SDK_STYLE_GUIDE): $(XODK)/docs/cpp_style.md
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_SDK)/THIRD_PARTY.md: $(XODK)/THIRD_PARTY.md
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_SDK)/make/%.mk: $(XODK)/make/%.mk
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_SDK)/make/print_flags.mk: $(XODK)/sdk/print_flags.mk
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_HOST_TOOLS)/check_kernel_imports.py $(XODK_HOST_TOOLS)/compact_unwind_tables.py: $(XODK_HOST_TOOLS)/%: $(XODK)/tools/%
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_HOST_TOOLS)/xodk: $(XODK)/tools/xodk/xodk.py $(XODK_HOST_TOOLS)/isonator.py
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_HOST_TOOLS)/isonator.py: $(XODK)/tools/xodk/isonator.py
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@
$(XODK_HOST_TOOLS)/xodk-%: $(XODK)/sdk/bin/xodk-%
	@mkdir -p $(@D)
	$(QUIET)cp -p $< $@

# Each third-party component's own licence and copyright notice, as SOURCE=NAME: shipped as LICENSES/third_party/NAME, since
# their licences ask for the notice to go with the binaries built from them (THIRD_PARTY.md lists what each covers).
# make/third_party_notices holds the notices of the two whose sources carry theirs in file headers only.
XODK_THIRD_PARTY_NOTICES := \
    third_party/picolibc/COPYING.picolibc=picolibc.txt \
    build/llvm/source/libcxx/LICENSE.TXT=llvm_runtimes.txt \
    third_party/lwip/COPYING=lwip.txt \
    third_party/libusbohci/LICENSE.txt=libusbohci.txt \
    third_party/SDL/LICENSE.txt=SDL.txt \
    third_party/SDL_image/LICENSE.txt=SDL_image.txt \
    third_party/SDL_ttf/LICENSE.txt=SDL_ttf.txt \
    third_party/SDL_mixer/LICENSE.txt=SDL_mixer.txt \
    third_party/SDL_net/LICENSE.txt=SDL_net.txt \
    third_party/TinySoundFont/LICENSE=TinySoundFont.txt \
    third_party/mbedtls/LICENSE=mbedtls.txt \
    third_party/freetype/docs/FTL.TXT=freetype_FTL.txt \
    third_party/zlib/LICENSE=zlib.txt \
    third_party/zlib/contrib/minizip/MiniZip64_info.txt=minizip.txt \
    third_party/libpng/LICENSE=libpng.txt \
    third_party/libjpeg-turbo/LICENSE.md=libjpeg-turbo.md \
    third_party/libjpeg-turbo/README.ijg=libjpeg-turbo_IJG.txt \
    third_party/cglm/LICENSE=cglm.txt \
    third_party/stb/LICENSE=stb.txt \
    third_party/yyjson/LICENSE=yyjson.txt \
    third_party/extract-xiso/LICENSE.TXT=extract-xiso.txt \
    third_party/vegur/LICENSE.txt=vegur.txt \
    make/third_party_notices/pl_mpeg.txt=pl_mpeg.txt \
    make/third_party_notices/hrtf_tables.txt=hrtf_tables.txt

# The licences, the data files and the samples are whole folders, kept in step (a sample's own build/ stays out).
# cxbe (GPL-2.0-or-later) ships its source beside its binary, in source/cxbe.
.PHONY: sdk_folders
sdk_folders:
	$(QUIET)mkdir -p $(XODK_SDK)
	$(QUIET)$(SYNC) $(XODK)/LICENSES/ $(XODK_SDK)/LICENSES/
	$(QUIET)cp -p $(XODK)/LICENSE $(XODK_SDK)/LICENSE
	$(QUIET)cp -p $(XODK)/LICENSE $(XODK_PACKAGE)/LICENSE
	$(QUIET)mkdir -p $(XODK_SDK)/LICENSES/third_party
	$(QUIET)for notice in $(XODK_THIRD_PARTY_NOTICES); do \
	    cp -p $(XODK)/$${notice%%=*} $(XODK_SDK)/LICENSES/third_party/$${notice##*=} || exit 1; \
	done
	$(QUIET)mkdir -p $(XODK_SDK)/source
	$(QUIET)$(SYNC) $(XODK)/tools/cxbe/ $(XODK_SDK)/source/cxbe/
	$(QUIET)mkdir -p $(XODK_SDK)/share/certificates
	$(QUIET)cp -p $(XODK)/third_party/ca_certificates/cacert.pem $(XODK_SDK)/share/certificates/mozilla_ca_bundle.pem
	$(QUIET)mkdir -p $(XODK_SDK)/share/fonts
	$(QUIET)cp -p $(XODK)/third_party/vegur/Vegur-Regular.otf $(XODK_SDK)/share/fonts/vegur_regular.otf
	$(QUIET)cp -p $(XODK)/third_party/vegur/Vegur-Bold.otf $(XODK_SDK)/share/fonts/vegur_bold.otf
	$(QUIET)cp -p $(XODK)/third_party/vegur/Vegur-Light.otf $(XODK_SDK)/share/fonts/vegur_light.otf
	$(QUIET)$(SYNC) --exclude build/ --exclude .vscode/ $(XODK)/sdk/samples/ $(XODK_SDK)/samples/
	$(QUIET)$(SYNC) $(XODK)/sdk/vscode/ $(XODK_SDK)/vscode/
	$(QUIET)mkdir -p $(XODK_SDK)/docs/images
	$(QUIET)$(SYNC) $(XODK)/sdk/docs/images/ $(XODK_SDK)/docs/images/
	$(QUIET)$(SYNC) --exclude build/ --exclude .vscode/ --exclude xodk_dash.xbe --exclude xodk_dash.version --exclude isonator_launcher.xbe $(XODK)/sdk/tools/ $(XODK_SDK)/tools/
	$(QUIET)rm -rf $(XODK_SDK)/vscode_extension
	$(QUIET)cp -p $(XODK)/package/README.md $(XODK_PACKAGE)/README.md
	$(QUIET)cp -p $(XODK)/package/AGENTS.md $(XODK_PACKAGE)/AGENTS.md
	$(QUIET)$(SYNC) --exclude build/ --exclude .vscode/ $(XODK)/package/hello_world/ $(XODK_PACKAGE)/hello_world/

# --- The package

# make package VERSION=X.Y.Z writes build/sdk/xodk_vX.Y.Z_<host>.zip: README.md, LICENSE, xodk/, vscode_extension/ and hello_world/
# in one folder of the zip's name, without any build output.
# The host tools are built for this machine, so a package is for one host system.
XODK_HOST_SYSTEM = $(XODK_HOST)_$(shell uname -m)

# The guides for coding agents (sdk/AGENTS.md and agents/) must name only what the SDK has: every package checks them.
.PHONY: check_agent_guide
check_agent_guide: sdk
	@echo "[ CHECK] AGENTS.md"
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/check_agent_guide.py $(XODK)/sdk/AGENTS.md $(XODK_SDK) $(XODK)/tools/xodk/xodk.py
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/check_agent_guide.py $(XODK)/sdk/agents/optimize.md $(XODK_SDK) $(XODK)/tools/xodk/xodk.py
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/check_agent_guide.py $(XODK)/sdk/agents/measurable_title.md $(XODK_SDK) $(XODK)/tools/xodk/xodk.py
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/check_agent_guide.py $(XODK)/sdk/agents/build_a_title.md $(XODK_SDK) $(XODK)/tools/xodk/xodk.py
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/check_agent_guide.py $(XODK)/sdk/agents/drive_a_console.md $(XODK_SDK) $(XODK)/tools/xodk/xodk.py
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/check_agent_guide.py $(XODK)/sdk/agents/ui.md $(XODK_SDK) $(XODK)/tools/xodk/xodk.py
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/check_agent_guide.py $(XODK)/sdk/agents/live.md $(XODK_SDK) $(XODK)/tools/xodk/xodk.py
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/generate_agent_findings.py --check

.PHONY: package
package: sdk dash isonator vscode_extension
ifeq ($(VERSION),)
	$(error make package needs VERSION=X.Y.Z)
endif
	$(QUIET)$(MAKE) --no-print-directory check_agent_guide
	@echo "[ ZIP  ] xodk_v$(VERSION)_$(XODK_HOST_SYSTEM).zip"
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/make_sdk_package.py $(XODK_PACKAGE) $(XODK_PACKAGE)/xodk_v$(VERSION)_$(XODK_HOST_SYSTEM).zip
