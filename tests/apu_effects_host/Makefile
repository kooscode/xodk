# The GP program's tests on the build machine (tests/apu_effects_host/main.cpp):
#     make -C tests/apu_effects_host        builds the frame runner and the test, runs it
# The frame runner (tools/dsp_frame_runner) and the DSP56300 assembler are Rust tools built with cargo into
# build/tools (the first run downloads their crates); the test compiles the driver's design code
# (src/audio/apu/effect_design.cpp) and the reference models (tests/common/effect_models.cpp) with the host's clang++,
# and runs the program as the SDK ships it (src/audio/dsp/effects.out) beside Ryzee119's passthrough, assembled here.

XODK := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../..)
XODK_LLVM ?= /opt/llvm-21.1.8
HOST_CXX ?= $(if $(wildcard $(XODK_LLVM)/bin/clang++),$(XODK_LLVM)/bin/clang++,clang++)
BUILD := $(XODK)/build/tests/apu_effects_host
TOOLS := $(XODK)/build/tools

ASSEMBLER := $(TOOLS)/cargo/bin/dsp56300-asm
RUNNER := $(TOOLS)/dsp_frame_runner/release/dsp_frame_runner
PROGRAM := $(XODK)/src/audio/dsp/effects.out
SYMBOLS := $(XODK)/build/generated/src/audio/dsp/effects_symbols.h

SOURCES := \
    $(XODK)/src/audio/apu/effect_design.cpp \
    $(XODK)/src/audio/apu/effect_presets.cpp \
    $(XODK)/tests/common/effect_models.cpp \
    $(XODK)/tests/apu_effects_host/main.cpp
HEADERS := $(XODK)/src/audio/apu/effect_design.hpp $(XODK)/src/audio/apu/effects.hpp $(XODK)/tests/common/effect_models.hpp $(SYMBOLS)
# The public headers as the SDK ships them (staged by `make headers` in the source tree), the private ones from src.
FLAGS := -std=c++23 -O1 -g -Wall -Wextra -Werror -I$(XODK)/build/sdk/xodk/include -I$(XODK)/src -I$(XODK)/build/generated/src -I$(XODK)/tests/common

.PHONY: all run clean
all: run

# cargo builds for this machine with its own C compiler: the test's HOST_CC and HOST_CXX, which its build scripts
# would take, are for the test alone.
CARGO := env -u HOST_CC -u HOST_CXX cargo
$(ASSEMBLER):
	$(CARGO) install dsp56300-asm --version 1.0.0 --locked --root $(TOOLS)/cargo

$(RUNNER): $(XODK)/tools/dsp_frame_runner/Cargo.toml $(XODK)/tools/dsp_frame_runner/Cargo.lock $(XODK)/tools/dsp_frame_runner/src/main.rs
	cd $(XODK)/tools/dsp_frame_runner && CARGO_TARGET_DIR=$(TOOLS)/dsp_frame_runner $(CARGO) build --release --locked

$(SYMBOLS): $(PROGRAM) $(XODK)/tools/generate_dsp_symbols.py
	$(or $(XODK_PYTHON),python3) -I $(XODK)/tools/generate_dsp_symbols.py $< $@ xodk::audio::apu::gp

$(BUILD)/passthrough.out: $(XODK)/tests/apu_effects_host/passthrough.a56 $(ASSEMBLER)
	@mkdir -p $(@D)
	$(ASSEMBLER) -f lod -o $@ $< 2> /dev/null

$(BUILD)/apu_effects_host: $(SOURCES) $(HEADERS) $(lastword $(MAKEFILE_LIST))
	$(MAKE) --no-print-directory -C $(XODK) headers
	@mkdir -p $(@D)
	$(HOST_CXX) $(FLAGS) $(SOURCES) -o $@

run: $(BUILD)/apu_effects_host $(RUNNER) $(BUILD)/passthrough.out
	@mkdir -p $(BUILD)/work
	timeout 600 $(BUILD)/apu_effects_host $(RUNNER) $(PROGRAM) $(BUILD)/passthrough.out $(BUILD)/work

clean:
	rm -rf $(BUILD)
