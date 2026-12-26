# The debug area: the debug output (output/, xodk::debug::output) and the debug screen's text (screen/,
# xodk::debug::screen).
# libxodk_debug.a.

DEBUG_SOURCES := \
    src/debug/output/output.cpp \
    src/debug/output/state_lines.cpp \
    src/debug/screen/screen.cpp \
    src/debug/c_api.cpp

DEBUG_ARCHIVE := $(LIBRARIES)/libxodk_debug.a
DEBUG_OBJECTS := $(call xodk_objects,$(DEBUG_SOURCES))
# Rebuilt when this file's flags change.
$(DEBUG_OBJECTS): $(XODK)/src/debug/debug.mk
# Private headers are named from src.
$(DEBUG_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
$(DEBUG_ARCHIVE): $(DEBUG_OBJECTS)
XODK_ARCHIVES += $(DEBUG_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/debug/output/output.h:xodk/debug/output.h \
    src/debug/output/output.hpp:xodk/debug/output.hpp \
    src/debug/screen/screen.h:xodk/debug/screen.h \
    src/debug/screen/screen.hpp:xodk/debug/screen.hpp
