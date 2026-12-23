# The toolchain: finds LLVM 21 and sets the target flags. Included by XODK's own Makefile and, in the SDK as it ships, by
# xodk.mk (titles).

# --- The host system

# XODK_HOST is linux, darwin (macOS) or windows. On Windows the build runs under native GNU make with a POSIX shell
# (sh.exe) on the PATH: programs carry .exe, paths are written C:/folder, and Python is python (python3 is the
# Microsoft Store's stub there).
ifeq ($(OS),Windows_NT)
XODK_HOST := windows
XODK_EXE := .exe
XODK_PYTHON ?= python
else
XODK_HOST := $(shell uname -s | tr A-Z a-z)
XODK_EXE :=
XODK_PYTHON ?= python3
endif

# --- Finding LLVM

# XODK_LLVM is the folder that holds bin/clang. The default is the release unpacked to /opt, then the
# distribution's LLVM 21 (Ubuntu 26.04: apt install clang-21 lld-21 llvm-21), then Homebrew's llvm@21 on macOS.
# Set it in the environment or on the make command line to use another one (on Windows always: no folder is searched).
ifeq ($(XODK_LLVM),)
XODK_LLVM := $(firstword $(foreach folder,/opt/llvm-21.1.8 /usr/lib/llvm-21 /opt/homebrew/opt/llvm@21 /usr/local/opt/llvm@21, \
    $(if $(wildcard $(folder)/bin/clang$(XODK_EXE)),$(folder))))
endif
ifeq ($(XODK_LLVM),)
ifeq ($(XODK_HOST),darwin)
$(error XODK needs LLVM 21: brew install llvm@21 lld@21, or set XODK_LLVM to the folder that holds bin/clang)
else ifeq ($(XODK_HOST),windows)
$(error XODK needs LLVM 21. Unpack LLVM's 21.1.8 release (clang+llvm-21.1.8-x86_64-pc-windows-msvc.tar.xz from \
github.com/llvm/llvm-project/releases/tag/llvmorg-21.1.8) to a folder without spaces and set XODK_LLVM to it, \
written with forward slashes (C:/llvm-21.1.8))
else
$(error XODK needs LLVM 21. Unpack LLVM's 21.1.8 release (LLVM-21.1.8-Linux-X64.tar.xz from \
github.com/llvm/llvm-project/releases/tag/llvmorg-21.1.8) to /opt/llvm-21.1.8, \
install the distribution's clang-21, lld-21 and llvm-21, or set XODK_LLVM to the folder that holds bin/clang)
endif
endif

XODK_CLANG_VERSION := $(shell $(XODK_LLVM)/bin/clang -dumpversion)
# libc++ is built from the same release as clang, so the major version must match the runtimes' (make/llvm_runtimes.mk).
# Older releases are refused too: clang 19.x-20.1.2 can emit SSE2 instructions for the Pentium III's SSE1
# (llvm/llvm-project#134607).
ifeq ($(filter 21.%,$(XODK_CLANG_VERSION)),)
$(error $(XODK_LLVM)/bin/clang is version $(XODK_CLANG_VERSION); XODK needs LLVM 21 (21.1.8 recommended))
endif

CC := $(XODK_LLVM)/bin/clang
CXX := $(XODK_LLVM)/bin/clang++
# lld-link sits beside clang, except in Homebrew, where lld is a formula of its own (lld@21).
LINKER := $(firstword $(wildcard $(XODK_LLVM)/bin/lld-link$(XODK_EXE) /opt/homebrew/opt/lld@21/bin/lld-link /usr/local/opt/lld@21/bin/lld-link))
ifeq ($(LINKER),)
$(error $(XODK_LLVM)/bin has no lld-link$(if $(filter darwin,$(XODK_HOST)), (brew install lld@21)); XODK links with LLVM 21's lld)
endif
ARCHIVER := $(XODK_LLVM)/bin/llvm-ar
OBJCOPY := $(XODK_LLVM)/bin/llvm-objcopy
NM := $(XODK_LLVM)/bin/llvm-nm
DLLTOOL := $(XODK_LLVM)/bin/llvm-dlltool
READOBJ := $(XODK_LLVM)/bin/llvm-readobj
HOST_CXX ?= c++
HOST_CC ?= cc

# --- The target

# 32-bit x86 for the Pentium III, the GNU (MinGW-style) target: Itanium C++ ABI, DWARF unwind tables, PE/COFF objects.
#   -femulated-tls       thread-local variables go through __emutls_get_address (src/runtime/c): MinGW's native
#                        TLS reads the NT TEB at fs:0x2C, which on the Xbox is not a TLS pointer
#   -fno-auto-import     every symbol is in the one image: no MinGW pointer indirection for external data
#   -U__MINGW32__        the console is not MinGW: ports and libc++ see a plain Windows target
XODK_TARGET_FLAGS := --target=i686-pc-windows-gnu -march=pentium3 -femulated-tls -fno-auto-import -U__MINGW32__ -U__MINGW64__

# What a title compiles against, all in the SDK: its include folder (XODK, SDL3, GLES), then the standard libraries in
# include/stdlib: libc++ (C++ only), XODK's additions to the C library (its <stdio.h> and friends add to picolibc's with
# #include_next) and picolibc. XODK's own build adds XODK_PRIVATE_INCLUDES (make/sdk.mk) for its libraries.
XODK_INCLUDE ?= $(XODK)/include
XODK_STDLIB_INCLUDE ?= $(XODK_INCLUDE)/stdlib
XODK_SYSTEM_INCLUDES = -nostdlibinc -isystem $(XODK_INCLUDE) $(XODK_PRIVATE_INCLUDES) -isystem $(XODK_STDLIB_INCLUDE) \
    -isystem $(XODK_STDLIB_INCLUDE)/c
XODK_CXX_INCLUDES = -nostdinc++ -isystem $(XODK_STDLIB_INCLUDE)/c++/v1

# Every XODK build defines XODK and _XBOX (the name XDK code tests for). The C++ runtime is linked into each title, so its
# headers declare no DLL imports.
XODK_DEFINES := -DXODK=1 -D_XBOX=1 -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS -D_LIBUNWIND_DISABLE_VISIBILITY_ANNOTATIONS

XODK_OPTIMIZE ?= -O2
XODK_DEBUG_INFO := -g -gdwarf-4
# While the SDK itself is built (the top-level Makefile sets XODK_SOURCE_ROOT), debug information and __FILE__ name its
# files relative to the source tree (the tree itself, the compilation directory, as "."), so the SDK's libraries and
# tools carry no folder of the machine that built them.
XODK_PATH_MAP := $(if $(XODK_SOURCE_ROOT),-ffile-prefix-map=$(XODK_SOURCE_ROOT)=.)
# Every function and variable in a section of its own, so the linker leaves out what a title never reaches (-opt:ref
# below): the SDK's libraries, the standard ones and the title's own code are all built this way.
XODK_SECTION_FLAGS := -ffunction-sections -fdata-sections

XODK_CFLAGS = $(XODK_TARGET_FLAGS) $(XODK_SYSTEM_INCLUDES) $(XODK_DEFINES) $(XODK_OPTIMIZE) $(XODK_DEBUG_INFO) \
    $(XODK_PATH_MAP) $(XODK_SECTION_FLAGS) -std=gnu17
XODK_CXXFLAGS = $(XODK_TARGET_FLAGS) $(XODK_CXX_INCLUDES) $(XODK_SYSTEM_INCLUDES) $(XODK_DEFINES) $(XODK_OPTIMIZE) \
    $(XODK_DEBUG_INFO) $(XODK_PATH_MAP) $(XODK_SECTION_FLAGS) -std=gnu++23
XODK_ASFLAGS = $(XODK_TARGET_FLAGS) $(XODK_SYSTEM_INCLUDES) $(XODK_DEFINES) $(XODK_DEBUG_INFO) $(XODK_PATH_MAP)

# The image: loaded at 0x10000 without relocations, the kernel's thread start-up enters it at the C runtime's entry.
# -opt:ref drops every section nothing reaches from the entry point (with -debug lld would keep them all), and
# -opt:safeicf merges identical functions whose address nothing takes (clang's address-significance tables say which).
# Sections named by the program (the .CRT$X* initializer tables, .ctors, .tls) are never dropped: lld keeps every
# section that is not a COMDAT one, and only -ffunction-sections and -fdata-sections make COMDAT ones.
XODK_LINKFLAGS := -lldmingw -machine:x86 -subsystem:windows -fixed -base:0x00010000 -entry:xodk_entry \
    -nodefaultlib -debug:dwarf -opt:ref -opt:safeicf -merge:.CRT=.rdata
# A build with SOURCE_DATE_EPOCH set (https://reproducible-builds.org/specs/source-date-epoch/) stamps that time instead of the
# clock: lld-link puts it in the PE header and the debug directory, cxbe in the XBE header and certificate, isonator in the
# disc image's volume descriptor, so two builds of the same sources are byte-identical.
ifneq ($(SOURCE_DATE_EPOCH),)
XODK_LINKFLAGS += -timestamp:$(SOURCE_DATE_EPOCH)
endif

# --- Output

# Quiet unless V=1.
ifeq ($(V),1)
QUIET :=
else
QUIET := @
endif
