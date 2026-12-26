# The Live sessions test's title: one of two consoles that meet in a session of an online service, through the public
# API alone (tests/live_sessions/run_pair.py runs the two in two xemus against a service on this PC; on consoles,
# deploy each build's build/xbox/ and read the debug output).
# It signs in for real: the machine's account in the configuration sector, the ticket files under E:\CACHE and the
# console's clock may change. The runner works on copies of the xemu folders; on a console, use one whose accounts
# and clock may change.
XODK_TITLE := Live sessions test
XODK_TITLE_ID := XO-987
XODK_TITLE_VERSION := 1
XODK_SOURCES := main.cpp

# host or guest: which of the two consoles the title is. The host creates a session and serves the guest; the guest
# searches for the session, joins it and exchanges data with the host.
LIVE_SESSIONS_ROLE ?= host
ifeq ($(filter host guest,$(LIVE_SESSIONS_ROLE)),)
$(error LIVE_SESSIONS_ROLE is host or guest)
endif
ifeq ($(LIVE_SESSIONS_ROLE),host)
XODK_CXXFLAGS_EXTRA += -DLIVE_SESSIONS_ROLE_HOST=1
endif

# The DNS server that answers the names of the service's servers, when it is not one the console's network settings
# name: the network is then started with the console's settings and this server. Empty: the console's own DNS
# servers, as a title signs in.
LIVE_SESSIONS_DNS ?=
XODK_CXXFLAGS_EXTRA += -DLIVE_SESSIONS_DNS='"$(LIVE_SESSIONS_DNS)"'

# yes: the guest takes the host's console address and session from the file host_address.txt beside the title, which
# a test run writes from the host's own lines, in place of the address in the search's result. Only for a service
# under test that hands out its own address as every host's; a title uses the search's result.
ifeq ($(LIVE_SESSIONS_HOST_FILE),yes)
XODK_CXXFLAGS_EXTRA += -DLIVE_SESSIONS_HOST_FILE=1
endif

# yes: the guest connects to the host without measuring the connection first, so that the key exchange is the first
# thing the two consoles send each other (behind restricted routers it then has to open the NAT by itself).
ifeq ($(LIVE_SESSIONS_NO_LOOKUP),yes)
XODK_CXXFLAGS_EXTRA += -DLIVE_SESSIONS_NO_LOOKUP=1
endif

# Seconds between the state lines the title prints from its start (every thread's stack, the DPC stack, the free
# memory; <xodk/debug/output.hpp>). 0 or empty: none.
LIVE_SESSIONS_STATE_LINES ?= 0
XODK_CXXFLAGS_EXTRA += -DLIVE_SESSIONS_STATE_LINES=$(if $(LIVE_SESSIONS_STATE_LINES),$(LIVE_SESSIONS_STATE_LINES),0)

include ../console_test.mk
