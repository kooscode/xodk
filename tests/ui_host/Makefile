# XODK UI's logic (src/ui) on a fake canvas, gamepad and video (fake_platform.cpp), built and run on the build machine:
#     make -C tests/ui_host        builds build/tests/ui_host/ui_host and runs it
# It compiles the sources with the host's clang++ (LLVM 21 from XODK_LLVM, as make/toolchain.mk finds it) and prints a
# PASS or FAIL line per check; the run fails when one fails.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/ui_host

UI_SOURCES := $(filter-out $(XODK)/src/ui/c_api.cpp,$(wildcard $(XODK)/src/ui/*.cpp))
SOURCES := \
    $(UI_SOURCES) \
    $(XODK)/src/input/screen_keyboard/screen_keyboard.cpp \
    $(XODK)/src/runtime/files/ini/ini.cpp \
    $(XODK)/src/runtime/files/safe_save/safe_save.cpp \
    $(XODK)/tests/ui_host/fake_platform.cpp \
    $(XODK)/tests/ui_host/main.cpp
HEADERS := $(wildcard $(XODK)/src/ui/*.h*) $(XODK)/src/graphics/canvas/canvas.hpp $(XODK)/src/input/gamepad/gamepad.hpp \
    $(XODK)/src/input/screen_keyboard/screen_keyboard.h $(XODK)/tests/ui_host/fake_platform.h
# Fields are written with designated initializers, as docs/ui.md shows them, leaving the rest at their defaults.
FLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -Wno-missing-designated-field-initializers -I$(XODK)/src -I$(BUILD)/include

.PHONY: all run clean
all: run

# The public headers where the SDK puts them (<xodk/ui/ui.hpp>, <xodk/graphics/canvas.hpp>, ...).
$(BUILD)/include.stamp: $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(BUILD)/include/xodk/ui $(BUILD)/include/xodk/graphics $(BUILD)/include/xodk/input $(BUILD)/include/xodk/runtime/files \
	    $(BUILD)/include/xodk/debug $(BUILD)/include/xodk/profile
	ln -sf $(XODK)/src/ui/ui.hpp $(BUILD)/include/xodk/ui/
	ln -sf $(XODK)/src/graphics/canvas/canvas.hpp $(XODK)/src/graphics/video/video.hpp $(BUILD)/include/xodk/graphics/
	ln -sf $(XODK)/src/input/gamepad/gamepad.hpp $(BUILD)/include/xodk/input/
	ln -sf $(XODK)/src/runtime/files/ini/ini.hpp $(XODK)/src/runtime/files/safe_save/safe_save.hpp $(BUILD)/include/xodk/runtime/files/
	ln -sf $(XODK)/src/debug/output/output.hpp $(BUILD)/include/xodk/debug/
	ln -sf $(XODK)/src/profile/profile.hpp $(BUILD)/include/xodk/profile/
	touch $@

$(BUILD)/ui_host: $(SOURCES) $(HEADERS) $(BUILD)/include.stamp $(lastword $(MAKEFILE_LIST))
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) -o $@

run: $(BUILD)/ui_host
	timeout 60 $(BUILD)/ui_host

clean:
	rm -rf $(BUILD)
