# The title area: the running title (its ID, name, sections and launch data) and launching others (xodk::title).
# libxodk_title.a.

TITLE_SOURCES := \
    src/title/running_title.cpp \
    src/title/launch.cpp \
    src/title/disc_images.cpp \
    src/title/exit_steps.cpp \
    src/title/xbe_names.cpp \
    src/title/c_api.cpp

TITLE_ARCHIVE := $(LIBRARIES)/libxodk_title.a
TITLE_OBJECTS := $(call xodk_objects,$(TITLE_SOURCES))
# Rebuilt when this file's flags change.
$(TITLE_OBJECTS): $(XODK)/src/title/title.mk
# Private headers are named from src.
$(TITLE_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
$(TITLE_ARCHIVE): $(TITLE_OBJECTS)
XODK_ARCHIVES += $(TITLE_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/title/title.h:xodk/title/title.h \
    src/title/title.hpp:xodk/title/title.hpp
