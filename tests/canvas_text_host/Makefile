# How the canvas steps its pen through a loaded font's glyphs (src/graphics/canvas/loaded_fonts.h: the advance FreeType
# gives and the font's letter spacing), built and run on the build machine:
#     make -C tests/canvas_text_host      builds build/tests/canvas_text_host/canvas_text_host and runs it
# It compiles with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a PASS or FAIL
# line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/canvas_text_host
CANVAS := $(XODK)/src/graphics/canvas
FLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -I$(XODK)/src -I$(BUILD)/include

.PHONY: all run clean
all: run

# The canvas's header where the SDK puts it (<xodk/graphics/canvas.hpp>).
$(BUILD)/include.stamp: $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/graphics
	ln -sf $(CANVAS)/canvas.hpp $(BUILD)/include/xodk/graphics/
	touch $@

$(BUILD)/canvas_text_host: $(XODK)/tests/canvas_text_host/main.cpp $(CANVAS)/loaded_fonts.h $(CANVAS)/canvas.hpp $(BUILD)/include.stamp
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $< -o $@

run: $(BUILD)/canvas_text_host
	timeout 60 $(BUILD)/canvas_text_host

clean:
	rm -rf $(BUILD)
