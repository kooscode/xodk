# The live area: Xbox Live for a title (src/live/live.hpp, sessions.hpp, friends.hpp and statistics.hpp, xodk::live):
# the sign-in of the console's stored users, their state at the service, the connection's NAT type and the events
# (live.cpp); the sessions between consoles: hosting, searching, a session's key, secure addresses and quality of
# service (sessions.cpp); the users' friends, requests, invitations and mute lists (friends.cpp); and the
# leaderboards (statistics.cpp). All run on the online area's sign-in, service clients and console sessions
# (src/online) and the network area, and reach the console through src/live/services.h, whose console side is
# console_services.cpp.
# libxodk_live.a, merged into libxodk.a.

LIVE_SOURCES := \
    src/live/live.cpp \
    src/live/sessions.cpp \
    src/live/friends.cpp \
    src/live/statistics.cpp \
    src/live/console_services.cpp \
    src/live/c_api.cpp

LIVE_ARCHIVE := $(LIBRARIES)/libxodk_live.a
LIVE_OBJECTS := $(call xodk_objects,$(LIVE_SOURCES))
# Rebuilt when this file's flags change.
$(LIVE_OBJECTS): $(XODK)/src/live/live.mk
# Private headers are named from src.
$(LIVE_OBJECTS): EXTRA_FLAGS := -I$(XODK)/src
$(LIVE_ARCHIVE): $(LIVE_OBJECTS)
XODK_ARCHIVES += $(LIVE_ARCHIVE)

# The area's public headers (beside their code) and where they go in the SDK's include folder.
XODK_PUBLIC_HEADERS += \
    src/live/friends.h:xodk/live/friends.h \
    src/live/friends.hpp:xodk/live/friends.hpp \
    src/live/live.h:xodk/live/live.h \
    src/live/live.hpp:xodk/live/live.hpp \
    src/live/sessions.h:xodk/live/sessions.h \
    src/live/sessions.hpp:xodk/live/sessions.hpp \
    src/live/statistics.h:xodk/live/statistics.h \
    src/live/statistics.hpp:xodk/live/statistics.hpp
