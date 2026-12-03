# The console area: the physical console: its drives and folders (storage/, xodk::console::storage), the saves the
# dashboard manages (saves/), the EEPROM settings (settings/), the front panel's LED (front_panel/), the kernel's version
# and exports, the temperatures and the CPU's use (system/).
# libxodk_console.a.

CONSOLE_SOURCES := \
    src/console/storage/drives.cpp \
    src/console/storage/format_volume.cpp \
    src/console/storage/directories.cpp \
    src/console/saves/saves.cpp \
    src/console/settings/settings.cpp \
    src/console/front_panel/led.cpp \
    src/console/system/kernel_version.cpp \
    src/console/system/kernel_exports.cpp \
    src/console/system/temperatures.cpp \
    src/console/system/processor_use.cpp \
    src/console/c_api.cpp

CONSOLE_ARCHIVE := $(LIBRARIES)/libxodk_console.a
CONSOLE_OBJECTS := $(call xodk_objects,$(CONSOLE_SOURCES))
# Rebuilt when this file's flags change.
$(CONSOLE_OBJECTS): $(XODK)/src/console/console.mk
# Private headers are named from src.
$(CONSOLE_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
$(CONSOLE_ARCHIVE): $(CONSOLE_OBJECTS)
XODK_ARCHIVES += $(CONSOLE_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/console/storage/storage.h:xodk/console/storage.h \
    src/console/storage/storage.hpp:xodk/console/storage.hpp \
    src/console/saves/saves.h:xodk/console/saves.h \
    src/console/saves/saves.hpp:xodk/console/saves.hpp \
    src/console/settings/settings.h:xodk/console/settings.h \
    src/console/settings/settings.hpp:xodk/console/settings.hpp \
    src/console/front_panel/front_panel.h:xodk/console/front_panel.h \
    src/console/front_panel/front_panel.hpp:xodk/console/front_panel.hpp \
    src/console/system/system.h:xodk/console/system.h \
    src/console/system/system.hpp:xodk/console/system.hpp
