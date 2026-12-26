# The profile area: the profiler's recorder (xodk::profile), read by `xodk profile` on the PC.
# libxodk_profile.a.

PROFILE_SOURCES := \
    src/profile/profile.cpp \
    src/profile/c_api.cpp

PROFILE_ARCHIVE := $(LIBRARIES)/libxodk_profile.a
PROFILE_OBJECTS := $(call xodk_objects,$(PROFILE_SOURCES))
# Rebuilt when this file's flags change.
$(PROFILE_OBJECTS): $(XODK)/src/profile/profile.mk
# Private headers are named from src.
$(PROFILE_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
$(PROFILE_ARCHIVE): $(PROFILE_OBJECTS)
XODK_ARCHIVES += $(PROFILE_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/profile/profile.h:xodk/profile/profile.h \
    src/profile/profile.hpp:xodk/profile/profile.hpp
