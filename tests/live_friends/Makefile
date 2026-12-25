# The Live friends test's title: one of two consoles whose users become friends at an online service, see each other,
# invite each other to a session and share a leaderboard, through the public API alone
# (tests/live_friends/run_pair.py runs the two in two xemus against a service on this PC; on consoles, deploy each
# build's build/xbox/ and read the debug output).
# It signs in for real: the machine's account in the configuration sector, the ticket and list files under E:\CACHE
# and the console's clock may change, and each user's friends list, mute list and leaderboard entry at the service
# change for the length of the run. The runner works on copies of the xemu folders; on a console, use one whose
# accounts and clock may change.
XODK_TITLE := Live friends test
XODK_TITLE_ID := XO-988
XODK_TITLE_VERSION := 1
XODK_SOURCES := main.cpp

# first or second: which of the two consoles the title is. The second asks the first to be friends; the first accepts,
# hosts a session and invites the second.
LIVE_FRIENDS_ROLE ?= first
ifeq ($(filter first second,$(LIVE_FRIENDS_ROLE)),)
$(error LIVE_FRIENDS_ROLE is first or second)
endif
ifeq ($(LIVE_FRIENDS_ROLE),first)
XODK_CXXFLAGS_EXTRA += -DLIVE_FRIENDS_ROLE_FIRST=1
endif

# The DNS server that answers the names of the service's servers, when it is not one the console's network settings
# name: the network is then started with the console's settings and this server. Empty: the console's own DNS
# servers, as a title signs in.
LIVE_FRIENDS_DNS ?=
XODK_CXXFLAGS_EXTRA += -DLIVE_FRIENDS_DNS='"$(LIVE_FRIENDS_DNS)"'

include ../console_test.mk
