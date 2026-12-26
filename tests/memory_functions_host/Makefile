# XODK's memcmp (src/runtime/c/memory_functions.cpp), built and run on the build machine:
#     make -C tests/memory_functions_host     builds build/tests/memory_functions_host/memory_functions_host and runs it
# The file is compiled with its functions renamed (xodk_memcmp, ...), so the test's own C library stays in use, and its
# results are checked against a byte-by-byte comparison. It prints a PASS or FAIL line per check; the run fails when one
# fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/memory_functions_host

SOURCES := $(XODK)/tests/memory_functions_host/main.cpp $(XODK)/src/runtime/c/memory_functions.cpp
RENAMES := -Dmemcpy=xodk_memcpy -Dmemmove=xodk_memmove -Dmemset=xodk_memset -Dmemcmp=xodk_memcmp
FLAGS := -std=c++23 -O2 -g -Wall -Wextra -Werror -fno-builtin -I$(XODK)/src

.PHONY: all run clean
all: run

$(BUILD)/memory_functions_host: $(SOURCES) $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(RENAMES) -c $(XODK)/src/runtime/c/memory_functions.cpp -o $(BUILD)/memory_functions.o
	$(HOST_CXX) $(FLAGS) $(XODK)/tests/memory_functions_host/main.cpp $(BUILD)/memory_functions.o -o $@

run: $(BUILD)/memory_functions_host
	timeout 120 $(BUILD)/memory_functions_host

clean:
	rm -rf $(BUILD)
