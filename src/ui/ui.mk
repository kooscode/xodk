# The ui area: XODK's widgets (panels, tabs, buttons, lists, trees, controls, dialogs, text boxes, the on-screen
# keyboard, toasts) on the canvas
# (src/graphics/canvas), in one theme. libxodk_ui.a.

UI_SOURCES := \
    src/ui/drawing.cpp \
    src/ui/frames.cpp \
    src/ui/buttons.cpp \
    src/ui/panels.cpp \
    src/ui/lists.cpp \
    src/ui/controls.cpp \
    src/ui/dialogs.cpp \
    src/ui/menus.cpp \
    src/ui/screen.cpp \
    src/ui/keyboard.cpp \
    src/ui/c_api.cpp

UI_ARCHIVE := $(LIBRARIES)/libxodk_ui.a
UI_OBJECTS := $(call xodk_objects,$(UI_SOURCES))
# Rebuilt when this file's flags change.
$(UI_OBJECTS): $(XODK)/src/ui/ui.mk
$(UI_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
$(UI_ARCHIVE): $(UI_OBJECTS)
XODK_ARCHIVES += $(UI_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/ui/ui.h:xodk/ui/ui.h \
    src/ui/ui.hpp:xodk/ui/ui.hpp
