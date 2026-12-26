# LLVM's runtimes: libc++, libc++abi, libunwind and compiler-rt's builtins, from the pinned LLVM release's source tarball,
# plus LLVM libc's shared headers, which libc++'s from_chars uses.
# `make fetch` downloads the tarball once into build/downloads, checks it against the SHA-256 below, unpacks those
# folders into build/llvm/source and applies XODK's patches to libc++ (make/libcxx/*.patch, each explaining itself in
# its first lines; relative to libc++'s folder, so they reach its headers and its sources alike); the build runs it
# when the folders are missing or a patch changed. To move the pin: change
# LLVM_RUNTIMES_VERSION and the hash (the release's .sig is signed with the keys at https://releases.llvm.org/release-keys.asc).

LLVM_RUNTIMES_VERSION := 21.1.8
LLVM_RUNTIMES_SHA256 := 4633a23617fa31a3ea51242586ea7fb1da7140e426bd62fc164261fe036aa142
LLVM_RUNTIMES_ARCHIVE := llvm-project-$(LLVM_RUNTIMES_VERSION).src.tar.xz
LLVM_RUNTIMES_URL := https://github.com/llvm/llvm-project/releases/download/llvmorg-$(LLVM_RUNTIMES_VERSION)/$(LLVM_RUNTIMES_ARCHIVE)

LLVM_RUNTIMES_PROJECTS := libcxx libcxxabi libunwind compiler-rt libc
LLVM_DOWNLOADS := $(XODK)/build/downloads
LLVM_SOURCE := $(XODK)/build/llvm/source

# Written once the tarball's hash has been checked, the projects unpacked and libc++ patched.
LLVM_UNPACKED := $(LLVM_SOURCE)/.xodk_unpacked_$(LLVM_RUNTIMES_VERSION)
LIBCXX_PATCHES := $(sort $(wildcard $(XODK)/make/libcxx/*.patch))

.PHONY: fetch
fetch: $(LLVM_UNPACKED)

$(LLVM_DOWNLOADS)/$(LLVM_RUNTIMES_ARCHIVE):
	@mkdir -p $(@D)
	@echo "[ GET  ] $(LLVM_RUNTIMES_ARCHIVE)"
	$(QUIET)curl --silent --show-error --location --fail --max-time 1800 --retry 3 --output $@.part $(LLVM_RUNTIMES_URL)
	$(QUIET){ sha256sum $@.part 2>/dev/null || shasum -a 256 $@.part; } | grep -q '^$(LLVM_RUNTIMES_SHA256) ' \
	    || { echo "$(LLVM_RUNTIMES_ARCHIVE): the download does not match its SHA-256 in make/llvm_runtimes.mk" >&2; exit 1; }
	$(QUIET)mv $@.part $@

$(LLVM_UNPACKED): $(LLVM_DOWNLOADS)/$(LLVM_RUNTIMES_ARCHIVE) $(LIBCXX_PATCHES)
	@echo "[ TAR  ] $(LLVM_RUNTIMES_PROJECTS)"
	$(QUIET)rm -rf $(LLVM_SOURCE) && mkdir -p $(LLVM_SOURCE)
	$(QUIET)tar -xJf $< -C $(LLVM_SOURCE) --strip-components=1 \
	    $(addprefix llvm-project-$(LLVM_RUNTIMES_VERSION).src/,$(LLVM_RUNTIMES_PROJECTS))
	$(QUIET)for patch in $(LIBCXX_PATCHES); do (cd $(LLVM_SOURCE)/libcxx && patch -p1 < $$patch) >/dev/null || exit 1; done
	$(QUIET)touch $@

# --- The C++ headers

# libc++'s headers as a title sees them: libc++'s include folder (patched as its sources are) plus XODK's site
# configuration (make/libcxx/__config_site), libc++'s default assertion handler, and libc++abi's public headers, in the
# SDK's include/stdlib/c++/v1.
LIBCXX_INCLUDE := $(XODK_STDLIB_INCLUDE)/c++/v1
LIBCXX_HEADERS := $(LIBCXX_INCLUDE)/.xodk_installed

$(LIBCXX_HEADERS): $(LLVM_UNPACKED) $(XODK)/make/libcxx/__config_site $(XODK)/make/libcxx/__external_threading
	@echo "[ HDR  ] libc++ headers"
	$(QUIET)rm -rf $(LIBCXX_INCLUDE) && mkdir -p $(LIBCXX_INCLUDE)
	$(QUIET)cp -R $(LLVM_SOURCE)/libcxx/include/. $(LIBCXX_INCLUDE)/
	$(QUIET)rm -f $(LIBCXX_INCLUDE)/CMakeLists.txt $(LIBCXX_INCLUDE)/__config_site.in $(LIBCXX_INCLUDE)/module.modulemap.in
	$(QUIET)cp $(XODK)/make/libcxx/__config_site $(XODK)/make/libcxx/__external_threading $(LIBCXX_INCLUDE)/
	$(QUIET)cp $(LLVM_SOURCE)/libcxx/vendor/llvm/default_assertion_handler.in $(LIBCXX_INCLUDE)/__assertion_handler
	$(QUIET)cp $(LLVM_SOURCE)/libcxxabi/include/cxxabi.h $(LLVM_SOURCE)/libcxxabi/include/__cxxabi_config.h $(LIBCXX_INCLUDE)/
	$(QUIET)touch $@

# --- libunwind

LIBUNWIND := build/llvm/source/libunwind/src
LIBUNWIND_SOURCES := libunwind.cpp UnwindLevel1.c UnwindLevel1-gcc-ext.c UnwindRegistersRestore.S UnwindRegistersSave.S
LIBUNWIND_OBJECTS := $(call xodk_objects,$(addprefix $(LIBUNWIND)/,$(LIBUNWIND_SOURCES)))
# Built as for MinGW: libunwind's other Windows branch names its _Unwind_* aliases with linker directives that do not
# resolve on this target, while the MinGW branch defines them as aliases.
# Rebuilt when this file's flags change.
$(LIBUNWIND_OBJECTS): $(XODK)/make/llvm_runtimes.mk
$(LIBUNWIND_OBJECTS): EXTRA_FLAGS := -I$(XODK)/build/llvm/source/libunwind/include -D_LIBUNWIND_IS_NATIVE_ONLY \
    -D__MINGW32__ -D_LIBUNWIND_HIDE_SYMBOLS -funwind-tables -fms-extensions
$(LIBUNWIND_OBJECTS): EXTRA_CFLAGS := -std=c99 -fexceptions
$(LIBUNWIND_OBJECTS): EXTRA_CXXFLAGS := -fno-exceptions -fno-rtti
$(LIBUNWIND_OBJECTS): $(LIBCXX_HEADERS) | $(LLVM_UNPACKED)
$(XODK)/$(LIBUNWIND)/%: | $(LLVM_UNPACKED) ;
# The unpacked sources are kept: make would otherwise delete them as intermediate files after a fresh build.
.PRECIOUS: $(XODK)/$(LIBUNWIND)/%
$(LIBRARIES)/libunwind.a: $(LIBUNWIND_OBJECTS)
XODK_ARCHIVES += $(LIBRARIES)/libunwind.a

# --- libc++abi

LIBCXXABI := build/llvm/source/libcxxabi/src
LIBCXXABI_SOURCES := cxa_aux_runtime.cpp cxa_default_handlers.cpp cxa_demangle.cpp cxa_exception_storage.cpp cxa_guard.cpp \
    cxa_handlers.cpp cxa_vector.cpp cxa_virtual.cpp stdlib_exception.cpp stdlib_stdexcept.cpp stdlib_typeinfo.cpp \
    abort_message.cpp fallback_malloc.cpp private_typeinfo.cpp stdlib_new_delete.cpp cxa_exception.cpp cxa_personality.cpp \
    cxa_thread_atexit.cpp
LIBCXXABI_OBJECTS := $(call xodk_objects,$(addprefix $(LIBCXXABI)/,$(LIBCXXABI_SOURCES)))
# Rebuilt when this file's flags change.
$(LIBCXXABI_OBJECTS): $(XODK)/make/llvm_runtimes.mk
$(LIBCXXABI_OBJECTS): EXTRA_FLAGS := -I$(XODK)/build/llvm/source/libcxxabi/include -I$(XODK)/build/llvm/source/libunwind/include \
    -I$(XODK)/build/llvm/source/libcxx/src -D_LIBCXXABI_BUILDING_LIBRARY -D_LIBCPP_BUILDING_LIBRARY \
    -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS -DLIBCXXABI_USE_LLVM_UNWINDER -fexceptions -funwind-tables
$(LIBCXXABI_OBJECTS): $(LIBCXX_HEADERS) | $(LLVM_UNPACKED)
$(XODK)/$(LIBCXXABI)/%: | $(LLVM_UNPACKED) ;
# The unpacked sources are kept: make would otherwise delete them as intermediate files after a fresh build.
.PRECIOUS: $(XODK)/$(LIBCXXABI)/%
# The default terminate handler names an uncaught exception's type as it is mangled ("St9bad_alloc"; c++filt or gdb
# reads it) instead of linking the demangler, 150 KB, into every title that can throw.
$(call xodk_objects,$(LIBCXXABI)/cxa_default_handlers.cpp): EXTRA_FLAGS += -DLIBCXXABI_NON_DEMANGLING_TERMINATE
$(LIBRARIES)/libc++abi.a: $(LIBCXXABI_OBJECTS)
XODK_ARCHIVES += $(LIBRARIES)/libc++abi.a

# --- libc++

LIBCXX := build/llvm/source/libcxx/src
LIBCXX_SOURCES := algorithm.cpp any.cpp bind.cpp call_once.cpp charconv.cpp chrono.cpp error_category.cpp exception.cpp \
    expected.cpp functional.cpp hash.cpp memory.cpp memory_resource.cpp new_handler.cpp new_helpers.cpp optional.cpp \
    print.cpp random_shuffle.cpp ryu/d2fixed.cpp ryu/d2s.cpp ryu/f2s.cpp stdexcept.cpp string.cpp system_error.cpp \
    typeinfo.cpp valarray.cpp variant.cpp vector.cpp verbose_abort.cpp \
    atomic.cpp barrier.cpp condition_variable_destructor.cpp condition_variable.cpp future.cpp mutex_destructor.cpp \
    mutex.cpp shared_mutex.cpp thread.cpp \
    random.cpp \
    fstream.cpp ios.cpp ios.instantiations.cpp iostream.cpp locale.cpp ostream.cpp regex.cpp strstream.cpp \
    filesystem/directory_entry.cpp filesystem/directory_iterator.cpp filesystem/filesystem_clock.cpp \
    filesystem/filesystem_error.cpp filesystem/operations.cpp filesystem/path.cpp \
    support/win32/compiler_rt_shims.cpp support/win32/locale_win32.cpp support/win32/support.cpp
LIBCXX_OBJECTS := $(call xodk_objects,$(addprefix $(LIBCXX)/,$(LIBCXX_SOURCES)))
# Rebuilt when this file's flags change.
$(LIBCXX_OBJECTS): $(XODK)/make/llvm_runtimes.mk
$(LIBCXX_OBJECTS): EXTRA_FLAGS := -I$(XODK)/$(LIBCXX) -I$(XODK)/build/llvm/source/libc -I$(XODK)/build/llvm/source/libcxxabi/include -D_LIBCPP_BUILDING_LIBRARY \
    -DLIBCXX_BUILDING_LIBCXXABI -DLIBC_NAMESPACE=__llvm_libc_common_utils -fexceptions -funwind-tables -Wno-user-defined-literals
$(LIBCXX_OBJECTS): $(LIBCXX_HEADERS) | $(LLVM_UNPACKED)
$(XODK)/$(LIBCXX)/%: | $(LLVM_UNPACKED) ;
# The unpacked sources are kept: make would otherwise delete them as intermediate files after a fresh build.
.PRECIOUS: $(XODK)/$(LIBCXX)/%
# locale.cpp's classic character table and lconv fields have a MinGW form (__pctype_func, which XODK's C runtime has)
# and none for other Windows targets; it alone is built as for MinGW (with a current MSVCRT version, so __strftime
# stays the inline one locale_win32.cpp agrees with).
$(call xodk_objects,$(LIBCXX)/locale.cpp): EXTRA_FLAGS += -D__MINGW32__ -D__MSVCRT_VERSION__=0x0800
# The filesystem library's posix_compat.h defines O_NONBLOCK, AT_FDCWD and AT_SYMLINK_NOFOLLOW for Windows C runtimes,
# which lack them; picolibc's <fcntl.h> has them, and libc++'s own definitions win in its code.
$(call xodk_objects,$(addprefix $(LIBCXX)/filesystem/,directory_entry.cpp directory_iterator.cpp operations.cpp)): \
    EXTRA_FLAGS += -Wno-macro-redefined
$(LIBRARIES)/libc++.a: $(LIBCXX_OBJECTS)
XODK_ARCHIVES += $(LIBRARIES)/libc++.a
