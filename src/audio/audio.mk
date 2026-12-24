# The audio area: the APU driver xodk::audio::apu (voices, envelopes, ADPCM, HRTF,
# mixbins, the GP DSP's effects) and its GP DSP program. libxodk_audio.a.
#
# The DSP program (src/audio/dsp/effects.a56) is assembled with Matt Borgerson's dsp56300-asm (MIT), a Rust tool, and its
# output (effects.out) is kept in the tree, so a build needs no Rust toolchain; `make dsp` assembles it again.
# The driver takes the program's addresses and layouts from a header
# generated from effects.out (tools/generate_dsp_symbols.py).

AUDIO_SOURCES := \
    src/audio/apu/engine.cpp \
    src/audio/apu/hardware_stop.cpp \
    src/audio/apu/voices.cpp \
    src/audio/apu/buffers.cpp \
    src/audio/apu/hrtf.cpp \
    src/audio/apu/scratch.cpp \
    src/audio/apu/effects.cpp \
    src/audio/apu/effect_design.cpp \
    src/audio/apu/effect_presets.cpp \
    src/audio/apu/voice_pool.cpp \
    src/audio/c_api.cpp

AUDIO_ARCHIVE := $(LIBRARIES)/libxodk_audio.a
AUDIO_OBJECTS := $(call xodk_objects,$(AUDIO_SOURCES))
AUDIO_DSP_PROGRAM := $(XODK)/src/audio/dsp/effects.out
AUDIO_DSP_SYMBOLS := $(XODK)/build/generated/src/audio/dsp/effects_symbols.h
$(AUDIO_DSP_SYMBOLS): $(AUDIO_DSP_PROGRAM) $(XODK)/tools/generate_dsp_symbols.py
	@echo "[ GEN  ] build/generated/src/audio/dsp/effects_symbols.h"
	$(QUIET)$(XODK_PYTHON) -I $(XODK)/tools/generate_dsp_symbols.py $< $@ xodk::audio::apu::gp
# Rebuilt when this file's flags change, and when the DSP program does.
$(AUDIO_OBJECTS): $(XODK)/src/audio/audio.mk $(AUDIO_DSP_PROGRAM) $(AUDIO_DSP_SYMBOLS)
# Private headers are named from src ("audio/apu/driver.h") and the generated ones from build/generated/src
# ("audio/dsp/effects_symbols.h"); #embed takes the DSP program from src/audio/dsp.
$(AUDIO_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src -I$(XODK)/build/generated/src --embed-dir=$(XODK)/src/audio/dsp -Wno-c23-extensions \
    -Wno-c++26-extensions
$(AUDIO_ARCHIVE): $(AUDIO_OBJECTS)
XODK_ARCHIVES += $(AUDIO_ARCHIVE)

# Assembling the DSP program again: installs dsp56300-asm (Rust, cargo) into build/tools/cargo once.
DSP_ASSEMBLER := $(XODK_BUILD)/tools/cargo/bin/dsp56300-asm
$(DSP_ASSEMBLER):
	@echo "[ HOST ] dsp56300-asm (cargo)"
	$(QUIET)cargo install dsp56300-asm --version 1.0.0 --locked --root $(XODK_BUILD)/tools/cargo

.PHONY: dsp
dsp: $(DSP_ASSEMBLER)
	@echo "[ DSP  ] effects.a56"
	$(QUIET)$(DSP_ASSEMBLER) -I $(XODK)/src/audio/dsp -f lod -o $(AUDIO_DSP_PROGRAM) $(XODK)/src/audio/dsp/effects.a56

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/audio/apu/apu.h:xodk/audio/apu.h \
    src/audio/apu/apu.hpp:xodk/audio/apu.hpp \
    src/audio/apu/effects.h:xodk/audio/effects.h \
    src/audio/apu/effects.hpp:xodk/audio/effects.hpp \
    src/audio/apu/voice_pool.h:xodk/audio/voice_pool.h \
    src/audio/apu/voice_pool.hpp:xodk/audio/voice_pool.hpp
