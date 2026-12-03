# The runtime area: what code runs on. The start-up and XODK's additions to the C
# library (c/), the Win32 subset (win32/), the kernel's imports (kernel/), the heap (dlmalloc) and contiguous memory for
# devices (memory/, xodk::runtime::memory), thread priorities (threads/, xodk::runtime::threads). libxodk_runtime.a; the kernel import library is libxboxkrnl.a.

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
    src/runtime/c_api.cpp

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
$(call xodk_objects,src/runtime/c/cxx_threads.cpp src/runtime/threads/priorities.cpp): $(LIBCXX_HEADERS)
# The heap: dlmalloc, upstream C (make/dlmalloc.mk).
include $(XODK)/make/dlmalloc.mk
$(RUNTIME_ARCHIVE): $(RUNTIME_OBJECTS) $(DLMALLOC_OBJECTS)
XODK_ARCHIVES += $(RUNTIME_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/runtime/memory/memory.h:xodk/runtime/memory.h \
    src/runtime/memory/memory.hpp:xodk/runtime/memory.hpp \
    src/runtime/threads/threads.h:xodk/runtime/threads.h \
    src/runtime/threads/threads.hpp:xodk/runtime/threads.hpp
