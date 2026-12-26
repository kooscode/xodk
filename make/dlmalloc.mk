# Doug Lea's malloc 2.8.6 (third_party/dlmalloc/malloc-2.8.6.c, unchanged; CC0; from https://gee.cs.oswego.edu/pub/misc/,
# SHA-256 103602c3fcbe200d5e257cdd7353d84bcc033d887bea3b245321319bf5401f47), the C library's heap, under its "dl" names
# (dlmalloc, dlfree, dlmemalign, ...): src/runtime/c/heap.cpp gives the standard names (malloc, free, ...) over them,
# with the profiler's record of each allocation. XODK's settings are compiler flags:
# memory from the C runtime's mmap/munmap (src/runtime/c/memory_mapping.cpp), which also return freed segments to
# the system; spin locks that wait with xodk_runtime_wait_for_heap_lock, which sleeps a millisecond (dlmalloc calls it
# as sched_yield, declared by picolibc's <sched.h> only for _POSIX_THREADS, which is defined for this file alone; a
# yield would never let a lower-priority holder of the lock run); 4 KB pages; 64 KB segments, the console's allocation
# granularity.
# struct mallinfo is picolibc's (<malloc.h>, the same fields), so dlmalloc does not declare its own.

DLMALLOC_SOURCES := third_party/dlmalloc/malloc-2.8.6.c
DLMALLOC_OBJECTS := $(call xodk_objects,$(DLMALLOC_SOURCES))
# Rebuilt when this file's flags change.
$(DLMALLOC_OBJECTS): $(XODK)/make/dlmalloc.mk
$(DLMALLOC_OBJECTS): EXTRA_FLAGS := -U_WIN32 -UWIN32 -DUSE_DL_PREFIX -DUSE_LOCKS=1 -DUSE_SPIN_LOCKS=1 -DHAVE_MORECORE=0 -DHAVE_MMAP=1 \
    -DMMAP_CLEARS=1 -Dmalloc_getpagesize=4096 -DDEFAULT_GRANULARITY=65536 -DLACKS_SYS_PARAM_H -include sched.h -D_POSIX_THREADS=1 \
    -Dsched_yield=xodk_runtime_wait_for_heap_lock -DSTRUCT_MALLINFO_DECLARED=1 -DMALLOC_INSPECT_ALL=1 \
    -ffreestanding -fno-builtin -w
