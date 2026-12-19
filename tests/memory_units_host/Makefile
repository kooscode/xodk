# Reading FATX volumes for memory units (src/console/memory_units/fatx_volume.cpp), built and run on the build machine:
#     make -C tests/memory_units_host        builds build/tests/memory_units_host/memory_units_host and runs it
# It compiles the reader with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it), with the public
# headers under the paths the SDK ships them at, and prints a PASS or FAIL line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/memory_units_host
CONSOLE := $(XODK)/src/console

SOURCES := $(CONSOLE)/memory_units/fatx_volume.cpp $(XODK)/tests/memory_units_host/main.cpp
HEADERS := $(CONSOLE)/memory_units/fatx_volume.h $(CONSOLE)/memory_units/memory_units.hpp $(CONSOLE)/storage/storage.hpp $(CONSOLE)/storage/fatx.h
FLAGS := -O1 -g -Wall -Wextra -Werror -I$(XODK)/src -I$(BUILD)/include

.PHONY: all run clean
all: run

# The public headers where the SDK puts them (<xodk/console/memory_units.hpp>, <xodk/console/storage.hpp>).
$(BUILD)/include.stamp: $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/console
	ln -sf $(CONSOLE)/memory_units/memory_units.hpp $(CONSOLE)/storage/storage.hpp $(BUILD)/include/xodk/console/
	touch $@

$(BUILD)/memory_units_host: $(SOURCES) $(HEADERS) $(BUILD)/include.stamp $(lastword $(MAKEFILE_LIST))
	$(HOST_CXX) -std=c++23 $(FLAGS) $(SOURCES) -o $@

run: $(BUILD)/memory_units_host
	timeout 60 $(BUILD)/memory_units_host

clean:
	rm -rf $(BUILD)
