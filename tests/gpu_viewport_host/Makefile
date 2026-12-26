# The viewport and window clip worked out from the render target (src/graphics/gpu/viewport.h), built and run on the
# build machine:
#     make -C tests/gpu_viewport_host     builds build/tests/gpu_viewport_host/gpu_viewport_host and runs it
# It compiles with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a PASS or FAIL
# line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/gpu_viewport_host

SOURCES := $(XODK)/tests/gpu_viewport_host/main.cpp
HEADERS := $(XODK)/src/graphics/gpu/viewport.h
FLAGS := -std=c++23 -O2 -g -Wall -Wextra -Werror -I$(XODK)/src

.PHONY: all run clean
all: run

$(BUILD)/gpu_viewport_host: $(SOURCES) $(HEADERS) $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) -o $@

run: $(BUILD)/gpu_viewport_host
	timeout 60 $(BUILD)/gpu_viewport_host

clean:
	rm -rf $(BUILD)
