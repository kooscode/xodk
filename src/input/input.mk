# The input area: the USB host (libusbohci, upstream C, make/libusbohci.mk, with its
# Xbox port and XODK's host API in src/input/usb), the XID driver for pads and remotes (src/input/xid), and gamepad button
# events on them (src/input/gamepad).
# libxodk_input.a. A title starts the host (usb::Start) and registers the drivers it uses; only those are linked in.

include $(XODK)/make/libusbohci.mk

INPUT_SOURCES := \
    src/input/usb/port.cpp \
    src/input/usb/host.cpp \
    src/input/xid/driver.cpp \
    src/input/gamepad/gamepad.cpp \
    src/input/screen_keyboard/screen_keyboard.cpp \
    src/input/c_api.cpp

INPUT_ARCHIVE := $(LIBRARIES)/libxodk_input.a
INPUT_OBJECTS := $(call xodk_objects,$(INPUT_SOURCES))
# Rebuilt when this file's flags change.
$(INPUT_OBJECTS): $(XODK)/src/input/input.mk
# Private headers are named from src ("input/xid/device.h").
$(INPUT_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
$(INPUT_ARCHIVE): $(INPUT_OBJECTS) $(LIBUSBOHCI_OBJECTS)
XODK_ARCHIVES += $(INPUT_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/input/gamepad/gamepad.h:xodk/input/gamepad.h \
    src/input/gamepad/gamepad.hpp:xodk/input/gamepad.hpp \
    src/input/usb/usb.h:xodk/input/usb.h \
    src/input/usb/usb.hpp:xodk/input/usb.hpp \
    src/input/xid/xid.h:xodk/input/xid.h \
    src/input/xid/xid.hpp:xodk/input/xid.hpp
