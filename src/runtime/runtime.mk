# The runtime area: what code runs on. The start-up and XODK's additions to the C
# library (c/), the Win32 subset (win32/), the kernel's imports (kernel/), the heap (dlmalloc) and contiguous memory for
# devices (memory/, xodk::runtime::memory), thread priorities (threads/, xodk::runtime::threads), and the files domain: INI and JSON
# documents and safe saves (files/ini/, files/json/ on yyjson, files/zip/ on minizip, files/safe_save/, xodk::runtime::files). libxodk_runtime.a; the kernel import library is libxboxkrnl.a.

# --- Kernel imports

# The stock kernel's exports, by ordinal, as an import library of xboxkrnl.exe.
KERNEL_IMPORTS := $(LIBRARIES)/libxboxkrnl.a
$(KERNEL_IMPORTS): $(XODK)/src/runtime/kernel/kernel_exports.def
	@mkdir -p $(@D)
	@echo "[ DEF  ] $(@F)"
	$(QUIET)$(DLLTOOL) -m i386 -k -d $< -l $@
XODK_ARCHIVES += $(KERNEL_IMPORTS)

# --- The runtime library

RUNTIME_SOURCES := \
    src/runtime/c/start_up.cpp \
    src/runtime/c/thread_local_storage.s \
    src/runtime/c/console_streams.cpp \
    src/runtime/c/locks.cpp \
    src/runtime/c/static_locks.cpp \
    src/runtime/c/memory_functions.cpp \
    src/runtime/c/heap.cpp \
    src/runtime/c/threads.cpp \
    src/runtime/c/time_and_signals.cpp \
    src/runtime/c/msvc_names.cpp \
    src/runtime/c/files.cpp \
    src/runtime/c/cxx_threads.cpp \
    src/runtime/c/emulated_tls.cpp \
    src/runtime/c/memory_mapping.cpp \
    src/runtime/c/system_configuration.cpp \
    src/runtime/win32/errors_and_handles.cpp \
    src/runtime/win32/debugging.cpp \
    src/runtime/win32/interlocked.cpp \
    src/runtime/win32/fiber_local_storage.cpp \
    src/runtime/win32/threads.cpp \
    src/runtime/win32/virtual_memory.cpp \
    src/runtime/win32/clocks.cpp \
    src/runtime/win32/messages_and_modules.cpp \
    src/runtime/win32/time_zones.cpp \
    src/runtime/win32/text_conversion.cpp \
    src/runtime/win32/paths.cpp \
    src/runtime/win32/find_files.cpp \
    src/runtime/win32/file_io.cpp \
    src/runtime/win32/file_management.cpp \
    src/runtime/win32/wide_files.cpp \
    src/runtime/win32/wait_queue.cpp \
    src/runtime/win32/synchronization.cpp \
    src/runtime/memory/contiguous_memory.cpp \
    src/runtime/memory/memory_statistics.cpp \
    src/runtime/threads/priorities.cpp \
    src/runtime/threads/stacks.cpp \
    src/runtime/c_api.cpp \
    src/runtime/files/safe_save/safe_save.cpp \
    src/runtime/files/safe_save/c_api.cpp \
    src/runtime/files/c_text.cpp \
    src/runtime/files/ini/ini.cpp \
    src/runtime/files/ini/c_api.cpp \
    src/runtime/files/json/json.cpp \
    src/runtime/files/json/c_api.cpp \
    src/runtime/files/zip/zip.cpp \
    src/runtime/files/zip/c_api.cpp

RUNTIME_ARCHIVE := $(LIBRARIES)/libxodk_runtime.a
RUNTIME_OBJECTS := $(call xodk_objects,$(RUNTIME_SOURCES))
# Rebuilt when this file's flags change.
$(RUNTIME_OBJECTS): $(XODK)/src/runtime/runtime.mk
# Private headers are named from src ("runtime/kernel/kernel.h").
$(RUNTIME_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
# picolibc declares its POSIX *_l functions only for _GNU_SOURCE.
$(call xodk_objects,src/runtime/c/msvc_names.cpp): EXTRA_FLAGS += -D_GNU_SOURCE
# The memory functions and the heap must not be turned into calls to themselves.
$(call xodk_objects,src/runtime/c/memory_functions.cpp): EXTRA_FLAGS += -ffreestanding -fno-builtin
# The C++ threading layer is built against libc++'s headers.
$(call xodk_objects,src/runtime/c/cxx_threads.cpp src/runtime/threads/priorities.cpp src/runtime/threads/stacks.cpp): $(LIBCXX_HEADERS)
# The heap: dlmalloc, upstream C (make/dlmalloc.mk).
include $(XODK)/make/dlmalloc.mk
# JSON's parser and writer: yyjson, upstream C (make/yyjson.mk), with its names private in json.cpp too.
include $(XODK)/make/yyjson.mk
$(call xodk_objects,src/runtime/files/json/json.cpp): EXTRA_FLAGS += $(YYJSON_FLAGS)
$(call xodk_objects,src/runtime/files/json/json.cpp): PRIVATE_SYMBOL_PREFIXES := $(YYJSON_PRIVATE_PREFIXES)
# Zip archives: zlib's minizip, upstream C (make/minizip.mk), with its names private in zip.cpp too.
include $(XODK)/make/minizip.mk
$(call xodk_objects,src/runtime/files/zip/zip.cpp): EXTRA_FLAGS += $(MINIZIP_FLAGS)
$(call xodk_objects,src/runtime/files/zip/zip.cpp): PRIVATE_SYMBOL_PREFIXES := $(MINIZIP_PRIVATE_PREFIXES)
$(RUNTIME_ARCHIVE): $(RUNTIME_OBJECTS) $(DLMALLOC_OBJECTS) $(YYJSON_OBJECTS) $(MINIZIP_OBJECTS)
XODK_ARCHIVES += $(RUNTIME_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/runtime/memory/memory.h:xodk/runtime/memory.h \
    src/runtime/memory/memory.hpp:xodk/runtime/memory.hpp \
    src/runtime/threads/threads.h:xodk/runtime/threads.h \
    src/runtime/threads/threads.hpp:xodk/runtime/threads.hpp \
    src/runtime/files/safe_save/safe_save.h:xodk/runtime/files/safe_save.h \
    src/runtime/files/safe_save/safe_save.hpp:xodk/runtime/files/safe_save.hpp \
    src/runtime/files/ini/ini.h:xodk/runtime/files/ini.h \
    src/runtime/files/ini/ini.hpp:xodk/runtime/files/ini.hpp \
    src/runtime/files/json/json.h:xodk/runtime/files/json.h \
    src/runtime/files/json/json.hpp:xodk/runtime/files/json.hpp \
    src/runtime/files/zip/zip.h:xodk/runtime/files/zip.h \
    src/runtime/files/zip/zip.hpp:xodk/runtime/files/zip.hpp \
    src/runtime/kernel/kernel.h:xodk/console/kernel.h \
    src/runtime/kernel/kernel_types.h:xodk/console/kernel_types.h \
    src/runtime/win32/include/ntstatus.h:xodk/console/ntstatus.h
