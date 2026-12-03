# Building a title with XODK. A title's Makefile names its sources and includes this file:
#
#     XODK_TITLE := Hello                  the name the dashboard shows
#     XODK_SOURCES := main.cpp             the title's sources, relative to its Makefile
#     include path/to/xodk/xodk.mk         this file, in the folder the SDK was unzipped to
#
# `make` builds build/xbox/: the title as it goes on a disc or into a folder on the console (default.xbe and the title's
# data files; anything else put there, copied or symlinked, goes along). `make iso` makes build/<XODK_TITLE>.iso of
# everything in build/xbox/ (spaces as underscores: My_Title.iso), and `make deploy` sends build/xbox/ to the console.
# Everything else goes into build/bin/: the objects, and main.exe, the same image with its DWARF debug information, for
# the debugger. build/ is beside the title's Makefile unless XODK_BUILD_DIR names another folder (relative to the
# Makefile's, or absolute); `make print-xbox-dir`, `make print-iso` and `make print-symbols` print the paths. `make clean` removes
# build/. The SDK is used as it ships: its libraries are prebuilt
# (lib/), its headers complete (include/), and nothing of it is built here. Optional settings, before the include:
#
#     XODK_TITLE_ID := XO-001                 the title ID (two letters and a number, or eight hex digits), which names the
#                                             title's saves folder E:\UDATA\<ID> (<xodk/console/saves.hpp>); FFFF0002 if unset
#     XODK_DISC_FILES := assets music.ogg       files and folders (relative to the Makefile) copied into build/xbox/; files
#                                             inside the folders may have spaces in their names, the names listed here not
#     XODK_THREAD_STACK_SIZE := 262144        the stack of each thread made without a size (std::thread, SDL's threads, C11
#                                             threads), in bytes: 128 KB by default. Each stack is memory set aside for the
#                                             whole life of the thread. main's stack is set apart (docs/porting.md)
#     XODK_CA_BUNDLE := yes                   Mozilla's certificate authorities (share/certificates, MPL-2.0) copied to
#                                             build/xbox/ca_bundle.pem, D:\ca_bundle.pem for xodk::network::tls
#     XODK_EXCEPTIONS := yes                  C++ exceptions in the title's code (off by default)
#     XODK_SDL_OPENGL := yes                  link SDL's OpenGL support even when the title's code does not call OpenGL
#                                             (by default it is linked when the code calls SDL_GL_*, or OpenGL and SDL)
#     XODK_CFLAGS_EXTRA, XODK_CXXFLAGS_EXTRA   more compile flags for the title's own sources
#     XODK_LIBRARIES_EXTRA                    more archives to link (full paths)
#     XODK_OPTIMIZE                           -O2 by default (-O0 with XODK_DEBUG = yes)
#     XODK_DEBUG := yes                       a build for the debugger, in build/debug/: the title's code at -O0, and
#                                             build/debug/bin/main.elf, main.exe's symbols as gdb reads them
#     XODK_DEBUG_KERNEL := yes                allow the debug kernel's exports (the title then needs a debug kit)
#     XODK_BUILD_DIR := ../build/apps/ftp     the build folder (default build, beside the Makefile); BUILD= still works
#     XODK_LLVM                               the folder that holds LLVM 21's bin/clang (make/toolchain.mk)
#     V=1                                     show every command
#
# Debugging (sdk/docs/debugging.md): on a console with OXOS's debugger (oxos_gdb); xemu is a
# console too, at the addresses `make xemu` prints.
#     make deploy          sends build/xbox/ to the console's development folder and starts it, waiting for gdb
#     make debug           a debug build, deployed, then gdb in this terminal attached to the console
#     make vscode          .vscode/ beside the Makefile for XODK's VS Code extension: F5 (files already there stay);
#                          make vscode_manual writes the C/C++ extension's configurations instead
#     make xemu            starts xemu as a console (the folder `xodk xemu setup` made), printing its settings
#     make xemu_settings   writes those settings into .vscode/settings.json; make xemu_stop stops xemu
#     make xemu_gdb_server an extra: the title's disc under xemu's own GDB server at localhost:XODK_XEMU_GDB_SERVER
#     make symbols         build/debug/main.elf, for another debugger front end
# Their settings: XODK_CONSOLE (the debugger, HOST[:PORT]: oxos-gdb.local:2159), XODK_FTP (the FTP server, HOST[:PORT];
# empty: found by broadcast), XODK_FTP_ACTIVE (active-mode FTP back to this address; xemu: 10.0.2.2), XODK_DEPLOY_NAME
# (the folder name), XODK_DEPLOY_FOLDER (the console's folder for titles: else the one the console names, else
# E:\XODK-DEV), XODK_GDB (gdb-multiarch), XODK_XEMU (xemu), XODK_XEMU_FOLDER (~/.xodk/xemu), XODK_XEMU_LOCK (a lock
# file xemu holds while it runs), XODK_XEMU_WINDOW (yes: xemu's window shows; by default it runs offscreen),
# XODK_GNU_OBJCOPY (GNU objcopy with pe-i386, for main.elf).
# A local.mk beside the Makefile, if there is one, is read first: the place for this machine's settings.

# In XODK's source tree this file is sdk/xodk.mk, beside the samples (sdk/samples): there a sample goes through the
# source tree's xodk.mk, which builds the SDK first and then includes the SDK's copy of this file.
ifneq ($(wildcard $(dir $(lastword $(MAKEFILE_LIST)))../make/sdk.mk),)
include $(dir $(lastword $(MAKEFILE_LIST)))../xodk.mk
else

XODK := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
XODK_HOST_TOOLS := $(XODK)/bin
-include $(CURDIR)/local.mk
# The title's build output: its own build/ folder, or XODK_BUILD_DIR (XODK's source tree puts it under the tree's build/
# instead).
XODK_BUILD_DIR ?= build
BUILD ?= $(abspath $(if $(filter /%,$(XODK_BUILD_DIR)),$(XODK_BUILD_DIR),$(CURDIR)/$(XODK_BUILD_DIR)))
SOURCE_ROOT := $(CURDIR)
# A debug build has a folder of its own, so that its objects never mix with the others.
XODK_BUILD_ROOT := $(BUILD)
ifeq ($(XODK_DEBUG),yes)
override BUILD := $(BUILD)/debug
XODK_OPTIMIZE ?= -O0
endif
# The outputs (default.xbe with the title's data files, and the ISO) are in OUTPUT; everything else (objects, main.exe,
# main.elf, shaders) in its bin/ folder, which BUILD names from here on.
OUTPUT := $(BUILD)
override BUILD := $(OUTPUT)/bin

ifeq ($(XODK_TITLE),)
$(error Set XODK_TITLE (the title's name) before including xodk.mk)
endif
ifeq ($(XODK_SOURCES),)
$(error Set XODK_SOURCES (the title's source files) before including xodk.mk)
endif

.DEFAULT_GOAL := all

include $(XODK)/make/toolchain.mk
include $(XODK)/make/rules.mk

# --- The SDK

# What every title links: libxodk.a (XODK, SDL3, GLES and the kernel's exports) and the standard libraries. Only the
# parts a title uses end up in it.
XODK_LINKED := \
    $(XODK)/lib/libxodk.a \
    $(XODK)/lib/libc++.a \
    $(XODK)/lib/libc++abi.a \
    $(XODK)/lib/libunwind.a \
    $(XODK)/lib/libc.a \
    $(XODK)/lib/libclang_rt.builtins.a
# The SDK's own archives are prebuilt and never remade by a title: without this rule rules.mk's %.a rule would match
# them, and a title's `make -B` would replace each with an empty archive.
ifneq ($(XODK_SOURCES),)
$(filter $(XODK)/lib/%,$(XODK_LINKED)):
	@test -s $@ || { echo "XODK: $@ is missing or empty: reinstall the SDK" >&2; exit 1; }
endif
CXBE := $(XODK_HOST_TOOLS)/cxbe
EXTRACT_XISO := $(XODK_HOST_TOOLS)/extract-xiso

XODK_MISSING := $(filter-out $(wildcard $(XODK_LINKED) $(CXBE) $(XODK)/include/xodk),$(XODK_LINKED) $(CXBE) $(XODK)/include/xodk)
ifneq ($(XODK_MISSING),)
$(error The SDK in $(XODK) is incomplete (missing $(XODK_MISSING)); use it as it ships, unzipped whole)
endif

# --- The title

TITLE_OBJECTS := $(call xodk_objects,$(XODK_SOURCES))

$(TITLE_OBJECTS): EXTRA_CFLAGS := $(XODK_CFLAGS_EXTRA)
# Without exceptions the title's code still gets unwind tables: the linker keeps one copy of each inline template
# function (std::vector's growth, say), maybe the title's, and the SDK's own exceptions (std::bad_alloc caught inside the
# OpenGL engine when memory runs out) unwind through it; a copy without tables stopped them and ended the title
# (2026-11-27, xemu).
ifeq ($(XODK_EXCEPTIONS),yes)
TITLE_EXCEPTIONS := -fexceptions -fcxx-exceptions
else
TITLE_EXCEPTIONS := -fno-exceptions -funwind-tables
endif
$(TITLE_OBJECTS): EXTRA_CXXFLAGS := $(TITLE_EXCEPTIONS) $(XODK_CXXFLAGS_EXTRA)

# The stack of each thread made without a size. Every byte of it is physical memory the thread holds from start to end,
# so it is kept small: the PE default (1 MB) cost a title 1 MB for each of SDL's audio, timer and I/O threads.
XODK_THREAD_STACK_SIZE ?= 131072

XBOX_DIR := $(OUTPUT)/xbox
# The disc image is named after the title, with spaces and the characters a file name cannot hold made underscores.
XODK_SPACE := $(subst ,, )
XODK_COMMA := ,
XODK_OPEN := (
XODK_CLOSE := )
ISO_NAME := $(subst /,_,$(subst \,_,$(subst :,_,$(subst *,_,$(subst ?,_,$(subst ",_,$(subst ',_,$(strip $(XODK_TITLE)))))))))
ISO_NAME := $(subst $(XODK_SPACE),_,$(subst $(XODK_COMMA),_,$(subst $(XODK_OPEN),_,$(subst $(XODK_CLOSE),_,$(ISO_NAME)))))
ISO := $(OUTPUT)/$(ISO_NAME).iso
DISC_FILES := $(addprefix $(XBOX_DIR)/,$(XODK_DISC_FILES)) $(if $(filter yes,$(XODK_CA_BUNDLE)),$(XBOX_DIR)/ca_bundle.pem)

.PHONY: all iso clean
all: $(XBOX_DIR)/default.xbe $(DISC_FILES) $(if $(filter yes,$(XODK_DEBUG)),$(BUILD)/main.elf)
iso: $(ISO)

# SDL's OpenGL support (SDL_GL_*, SDL's "opengl" renderer) brings the whole OpenGL engine with it, so it is linked only
# into a title that uses OpenGL with SDL: one whose code (or extra libraries) calls an SDL_GL_ function, or calls both
# OpenGL (gl*, egl*) and SDL. XODK_SDL_OPENGL := yes links it in any case (a title that only asks SDL for its "opengl"
# renderer by name), no links it never.
XODK_SDL_OPENGL_SYMBOL := $(XODK)/lib/sdl_opengl.o
ifeq ($(XODK_SDL_OPENGL),yes)
XODK_SDL_OPENGL_FLAG = $(XODK_SDL_OPENGL_SYMBOL)
else ifeq ($(XODK_SDL_OPENGL),no)
XODK_SDL_OPENGL_FLAG =
else
XODK_SDL_OPENGL_FLAG = $$($(NM) --undefined-only --format=just-symbols $(TITLE_OBJECTS) $(XODK_LIBRARIES_EXTRA) 2>/dev/null \
    | awk '/^_SDL_GL_/ { both = 1 } /^_SDL_/ { sdl = 1 } /^_(gl|egl)[A-Z]/ { gl = 1 } \
        END { if (both || (sdl && gl)) print "$(XODK_SDL_OPENGL_SYMBOL)" }')
endif

# After linking, the image must import only the stock retail kernel's exports, or it would not load on a
# retail console; the link fails otherwise. Then the unwind tables of the code the linker left out go too (the linker
# keeps every object's tables whole).
$(BUILD)/main.exe: $(TITLE_OBJECTS) $(XODK_LINKED) $(XODK_LIBRARIES_EXTRA) $(XODK_HOST_TOOLS)/compact_unwind_tables.py
	@echo "[ LINK ] main.exe"
	$(QUIET)$(LINKER) $(XODK_LINKFLAGS) -stack:$(XODK_THREAD_STACK_SIZE) $(XODK_SDL_OPENGL_FLAG) -out:$@ $(TITLE_OBJECTS) $(XODK_LIBRARIES_EXTRA) $(XODK_LINKED)
	$(QUIET)python3 -I $(XODK_HOST_TOOLS)/check_kernel_imports.py $(READOBJ) $@ $(if $(filter yes,$(XODK_DEBUG_KERNEL)),--debug-kernel) \
	    || { rm -f $@; exit 1; }
	$(QUIET)python3 -I $(XODK_HOST_TOOLS)/compact_unwind_tables.py $@ || { rm -f $@; exit 1; }

# The XBE carries no debug information: it is built from a copy of the image without it. A title without its own ID
# shares the saves folder of every other such title (E:\UDATA\FFFF0002), so the build warns.
$(XBOX_DIR)/default.xbe: $(BUILD)/main.exe $(CXBE)
	@mkdir -p $(@D)
	@echo "[ XBE  ] default.xbe"
	$(if $(XODK_TITLE_ID),,@echo "warning: XODK_TITLE_ID is not set, so $(XODK_TITLE) shares the saves folder FFFF0002 with every title without one;" \
	    "set XODK_TITLE_ID := XX-NNN (two letters and a number) or eight hex digits before including xodk.mk" >&2)
	$(QUIET)$(OBJCOPY) --strip-debug $< $(BUILD)/main_stripped.exe
	$(QUIET)$(CXBE) -OUT:$@ -TITLE:'$(XODK_TITLE)' $(if $(XODK_TITLE_ID),-TITLEID:'$(XODK_TITLE_ID)') $(BUILD)/main_stripped.exe >/dev/null

# Mozilla's certificate authorities, a data file of their own licence (MPL-2.0) beside the title's code.
$(XBOX_DIR)/ca_bundle.pem: $(XODK)/share/certificates/mozilla_ca_bundle.pem
	@mkdir -p $(@D)
	@echo "[ COPY ] ca_bundle.pem"
	$(QUIET)cp $< $@

# The title's data files, copied as they are (folders with everything in them).
# A copied folder is copied again when any file in it changes; spaces in those files' names are escaped for make.
$(XBOX_DIR)/%: $(CURDIR)/% $(shell find $(XODK_DISC_FILES) -type f 2>/dev/null | sed 's/ /\\ /g')
	@mkdir -p $(@D)
	@echo "[ COPY ] $*"
	$(QUIET)rm -rf "$@" && cp -R "$<" "$@"

# extract-xiso loses its way in symlinked folders, so the image is made from a copy of build/xbox/ with the links
# followed (hard links where the files allow it). It is made again at every `make iso`: files put into build/xbox/ by
# hand are not known to make.
.PHONY: $(ISO)
$(ISO): $(XBOX_DIR)/default.xbe $(DISC_FILES) $(EXTRACT_XISO)
	@echo "[ ISO  ] $(ISO_NAME).iso"
	$(QUIET)rm -rf $(BUILD)/iso && { cp -RlL $(XBOX_DIR) $(BUILD)/iso 2>/dev/null || { rm -rf $(BUILD)/iso && cp -RL $(XBOX_DIR) $(BUILD)/iso; }; }
	$(QUIET)$(EXTRACT_XISO) -c $(BUILD)/iso $@ >/dev/null && rm -rf $(BUILD)/iso

clean:
	rm -rf $(XODK_BUILD_ROOT)

# --- Debugging

XODK_TOOL := python3 -I $(XODK_HOST_TOOLS)/xodk
# The console, as VS Code's settings name it (its tasks pass them, empty when not set: an empty one takes the default):
# the debugger HOST[:PORT] (2159 by default), the FTP server HOST[:PORT] (empty: found by broadcast) and the address the
# console connects back to for active-mode FTP (empty: passive). xemu is a console at the addresses `make xemu` prints.
XODK_CONSOLE := $(or $(strip $(XODK_CONSOLE)),oxos-gdb.local)
XODK_FTP ?=
XODK_FTP_ACTIVE ?=
XODK_CONSOLE_GDB = $(if $(findstring :,$(XODK_CONSOLE)),$(XODK_CONSOLE),$(XODK_CONSOLE):2159)
XODK_DEPLOY_NAME ?= $(notdir $(CURDIR))
XODK_DEPLOY_FOLDER ?=
XODK_DEPLOY_OPTIONS = --name $(XODK_DEPLOY_NAME) $(if $(strip $(XODK_DEPLOY_FOLDER)),--folder '$(strip $(XODK_DEPLOY_FOLDER))') \
    --console $(XODK_CONSOLE) $(if $(strip $(XODK_FTP)),--ftp $(strip $(XODK_FTP))) \
    $(if $(strip $(XODK_FTP_ACTIVE)),--active-address $(strip $(XODK_FTP_ACTIVE)))
XODK_GDB := $(or $(strip $(XODK_GDB)),gdb-multiarch)
XODK_XEMU := $(or $(strip $(XODK_XEMU)),xemu)
XODK_XEMU_FOLDER := $(or $(strip $(XODK_XEMU_FOLDER)),$(HOME)/.xodk/xemu)
XODK_XEMU_LOCK ?=
XODK_GNU_OBJCOPY ?= objcopy
# The PC's ports xemu forwards to its FTP server and debugger (not 2159, which a serial bridge takes), and xemu's own
# GDB server's.
XODK_XEMU_FTP_PORT ?= 12121
XODK_XEMU_DEBUGGER_PORT ?= 12159
XODK_XEMU_GDB_SERVER ?= 1234
XODK_XEMU_OPTIONS = --xemu $(XODK_XEMU) --ftp-port $(XODK_XEMU_FTP_PORT) --gdb-port $(XODK_XEMU_DEBUGGER_PORT) \
    $(if $(XODK_XEMU_LOCK),--lock $(XODK_XEMU_LOCK)) $(if $(filter yes,$(XODK_XEMU_WINDOW)),--window)

# main.exe's debug information and symbols in an ELF file at the same addresses (the XBE is loaded where main.exe was
# linked, 0x10000, without relocations), which gdb reads without taking the title for a Windows program. COFF puts '_'
# before every C name (and so before C++'s _Z names), which the copy takes off again, so gdb can demangle them.
$(BUILD)/main.elf: $(BUILD)/main.exe
	@echo "[ ELF  ] main.elf"
	$(QUIET)$(NM) $< | awk '$$3 ~ /^_/ { print $$3, substr($$3, 2) }' | sort -u > $(BUILD)/main.elf.names
	$(QUIET)$(XODK_GNU_OBJCOPY) --redefine-syms=$(BUILD)/main.elf.names -O elf32-i386 $< $@ \
	    || { echo "XODK: main.elf needs GNU objcopy with pe-i386 and elf32-i386 (binutils); set XODK_GNU_OBJCOPY" >&2; rm -f $@; exit 1; }

.PHONY: symbols deploy debug wait_for_console vscode_manual print-sdk xemu xemu_settings xemu_gdb_server xemu_stop vscode print-xbox-dir print-symbols print-iso
symbols: $(BUILD)/main.elf

# For scripts: the output folder's, the ISO's and the symbol file's absolute paths, one line and nothing else.
print-xbox-dir:
	@echo $(XBOX_DIR)
print-symbols:
	@echo $(BUILD)/main.exe
print-iso:
	@echo $(ISO)

deploy: all
	$(XODK_TOOL) deploy $(XBOX_DIR) $(XODK_DEPLOY_OPTIONS)

# Before gdb attaches: the debugger answers (gdb connecting earlier can stall in xemu's port forward).
wait_for_console:
	$(XODK_TOOL) wait $(XODK_CONSOLE_GDB)

# xemu as a console (the folder `xodk xemu setup` made): started, with the settings that reach it printed;
# xemu_settings writes them into .vscode/settings.json.
xemu:
	$(XODK_TOOL) xemu start $(XODK_XEMU_FOLDER) $(XODK_XEMU_OPTIONS)
xemu_settings:
	$(XODK_TOOL) xemu settings $(CURDIR)/.vscode/settings.json --ftp-port $(XODK_XEMU_FTP_PORT) --gdb-port $(XODK_XEMU_DEBUGGER_PORT)
xemu_stop:
	$(XODK_TOOL) xemu stop $(XODK_XEMU_FOLDER)

# An extra: the title's disc in xemu under xemu's own GDB server, paused at power-on (sdk/docs/debugging.md).
xemu_gdb_server: $(ISO) $(if $(filter yes,$(XODK_DEBUG)),$(BUILD)/main.elf)
	$(XODK_TOOL) xemu start $(XODK_XEMU_FOLDER) $(XODK_XEMU_OPTIONS) --iso $(ISO) --emulator-gdb $(XODK_XEMU_GDB_SERVER)

# The terminal's debugger: always a debug build.
ifeq ($(XODK_DEBUG),yes)
debug: deploy
	$(XODK_GDB) -q -ex 'set confirm off' -ex 'target extended-remote $(XODK_CONSOLE_GDB)' $(BUILD)/main.elf
else
debug:
	$(QUIET)$(MAKE) --no-print-directory XODK_DEBUG=yes $@
endif

vscode:
	$(XODK_TOOL) vscode $(XODK)/vscode $(CURDIR)/.vscode --sdk $(XODK) --debug-build $(XODK_BUILD_ROOT)/debug/bin
vscode_manual:
	$(XODK_TOOL) vscode $(XODK)/vscode/manual $(CURDIR)/.vscode --sdk $(XODK) --debug-build $(XODK_BUILD_ROOT)/debug/bin

# For XODK's VS Code extension and other scripts: the SDK's folder, one line.
print-sdk:
	@echo $(XODK)

endif
